#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "session/session.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::vector<std::byte> MakePayload(std::size_t len) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((i * 53U + 19U) & 0xFFU);
    }
    return out;
}

std::vector<std::byte> BuildSingleFileTorrentBytes(std::string name,
                                                   std::span<const std::byte> payload,
                                                   std::uint32_t piece_length) {
    std::string pieces;
    for (std::size_t off = 0; off < payload.size(); off += piece_length) {
        const std::size_t len = std::min<std::size_t>(piece_length, payload.size() - off);
        const auto d = harbour::Sha1Digest(payload.subspan(off, len));
        pieces.append(reinterpret_cast<const char*>(d.data()), d.size());
    }
    harbour::BencodeDict info;
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(payload.size())});
    info.emplace("name", harbour::BencodeValue{std::move(name)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_length)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces)});

    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
}

} // namespace

TEST(FastResumeIntegrationTest, ReportsPartialAvailabilityBeforeCompletion) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_partial_availability";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    constexpr std::uint32_t kPieceLen = 32768U;
    const auto payload = MakePayload(2U * kPieceLen);
    const auto torrent = BuildSingleFileTorrentBytes("partial.bin", payload, kPieceLen);
    {
        std::ofstream out(root / "partial.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()), kPieceLen);
        ASSERT_TRUE(out.good());
    }

    harbour::SessionSettings cfg;
    cfg.download_dir = root;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());
    ASSERT_TRUE(session.AddTorrentBytes(torrent, root).has_value());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool checked = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() &&
            snap->torrents.front().state == harbour::TorrentState::Downloading) {
            const auto& row = snap->torrents.front();
            EXPECT_GT(row.added_unix_time, 0);
            EXPECT_EQ(row.completed_unix_time, 0);
            EXPECT_DOUBLE_EQ(row.availability, 0.5);
            checked = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_TRUE(checked);
    session.Stop();
    std::filesystem::remove_all(root);
}

TEST(FastResumeIntegrationTest, PersistsStateAcrossRestartAndDetectsTamperedFile) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_fast_resume_test";
    const auto dl_dir = root / "dl";
    const auto state_dir = root / "state";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(state_dir);

    const auto payload = MakePayload(65536);
    {
        std::ofstream out(dl_dir / "resume_test.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    constexpr std::uint32_t kPieceLen = 32768U;
    std::string pieces;
    for (std::size_t off = 0; off < payload.size(); off += kPieceLen) {
        const auto d =
            harbour::Sha1Digest(std::span<const std::byte>(payload.data() + off, kPieceLen));
        pieces.append(reinterpret_cast<const char*>(d.data()), d.size());
    }

    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("resume_test.bin")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(payload.size())});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(kPieceLen)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces)});
    harbour::BencodeDict tor;
    tor.emplace("info", harbour::BencodeValue{std::move(info)});
    const auto torrent_bytes = harbour::EncodeBencode(harbour::BencodeValue{std::move(tor)});

    std::int64_t added = 0;
    std::int64_t completed = 0;
    // Run 1: check files -> Seeding -> Stop persists .torrent and .resume
    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session s1(cfg);
        ASSERT_TRUE(s1.Start().has_value());
        ASSERT_TRUE(s1.AddTorrentBytes(torrent_bytes, dl_dir).has_value());

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        bool ready = false;
        while (!ready && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s1.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        ASSERT_TRUE(ready);
        added = s1.GetSnapshot()->torrents.front().added_unix_time;
        completed = s1.GetSnapshot()->torrents.front().completed_unix_time;
        EXPECT_GT(added, 0);
        EXPECT_GE(completed, added);
        s1.Stop();
    }

    // Run 2: restart Session with same state_dir -> loads torrent automatically & resumes as
    // Seeding
    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session s2(cfg);
        ASSERT_TRUE(s2.Start().has_value());

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        bool loaded_seeding = false;
        while (!loaded_seeding && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s2.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                EXPECT_EQ(snap->torrents.front().added_unix_time, added);
                EXPECT_EQ(snap->torrents.front().completed_unix_time, completed);
                EXPECT_DOUBLE_EQ(snap->torrents.front().availability, 1.0);
                loaded_seeding = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        EXPECT_TRUE(loaded_seeding);
        s2.Stop();
    }

    // Tamper: delete target file on disk, then restart -> must NOT blindly trust resume bitfield
    std::filesystem::remove(dl_dir / "resume_test.bin");
    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session s3(cfg);
        ASSERT_TRUE(s3.Start().has_value());

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        bool fell_back_to_downloading = false;
        while (!fell_back_to_downloading && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s3.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Downloading &&
                snap->torrents[0].verified_bytes == 0ULL) {
                fell_back_to_downloading = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        EXPECT_TRUE(fell_back_to_downloading);
        s3.Stop();
    }

    std::filesystem::remove_all(root);
}

TEST(FastResumeIntegrationTest, MovesStorageAndForcesRecheckAcrossRestart) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_move_recheck_int";
    const auto dl_dir = root / "downloads";
    const auto moved_dir = root / "moved";
    const auto state_dir = root / "state";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(moved_dir);
    std::filesystem::create_directories(state_dir);

    std::vector<std::byte> payload(32768);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>((i * 29U + 5U) & 0xFFU);
    }
    const auto torrent_bytes = BuildSingleFileTorrentBytes("move_test.bin", payload, 16384);
    {
        std::ofstream out(dl_dir / "move_test.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session s1(cfg);
        ASSERT_TRUE(s1.Start().has_value());
        auto tid = s1.AddTorrentBytes(torrent_bytes, dl_dir);
        ASSERT_TRUE(tid.has_value());

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        bool seeding = false;
        while (!seeding && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s1.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                seeding = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        ASSERT_TRUE(seeding);

        s1.MoveStorage(*tid, moved_dir);
        bool moved_ok = false;
        while (!moved_ok && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s1.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding &&
                snap->torrents[0].save_path == moved_dir.string()) {
                moved_ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        ASSERT_TRUE(moved_ok);
        EXPECT_FALSE(std::filesystem::exists(dl_dir / "move_test.bin"));
        EXPECT_TRUE(std::filesystem::exists(moved_dir / "move_test.bin"));

        s1.ForceRecheck(*tid);
        bool rechecked_ok = false;
        while (!rechecked_ok && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s1.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding &&
                snap->torrents[0].verified_bytes == payload.size()) {
                rechecked_ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        EXPECT_TRUE(rechecked_ok);
        s1.Stop();
    }

    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session s2(cfg);
        ASSERT_TRUE(s2.Start().has_value());

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        bool persisted_moved = false;
        while (!persisted_moved && std::chrono::steady_clock::now() < deadline) {
            const auto snap = s2.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding &&
                snap->torrents[0].save_path == moved_dir.string()) {
                persisted_moved = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        EXPECT_TRUE(persisted_moved);
        s2.Stop();
    }

    std::filesystem::remove_all(root);
}
