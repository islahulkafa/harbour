#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "platform/socket.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/url.hpp"

namespace {

std::vector<std::byte> MakeDeterministicBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 73U + (i >> 5U)) & 0xFFU);
    }
    return out;
}

std::vector<std::byte> ReadFileAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

} // namespace

TEST(LoopbackSwarmIntegrationTest, TransfersMultiFileTorrentViaLoopbackHttpTracker) {
    const auto root_dir = std::filesystem::temp_directory_path() / "harbour_swarm_integ";
    const auto seed_dir = root_dir / "seed";
    const auto leech_dir = root_dir / "leech";
    std::filesystem::remove_all(root_dir);
    std::filesystem::create_directories(seed_dir / "pkg" / "sub");
    std::filesystem::create_directories(leech_dir);

    // 3 files totaling ~400 KiB across 32 KiB pieces
    const auto f1 = MakeDeterministicBytes(120000, 1);
    const auto f2 = MakeDeterministicBytes(150000, 2);
    const auto f3 = MakeDeterministicBytes(140000, 3);

    {
        std::ofstream o1(seed_dir / "pkg" / "a.bin", std::ios::binary);
        o1.write(reinterpret_cast<const char*>(f1.data()), static_cast<std::streamsize>(f1.size()));
        std::ofstream o2(seed_dir / "pkg" / "sub" / "b.bin", std::ios::binary);
        o2.write(reinterpret_cast<const char*>(f2.data()), static_cast<std::streamsize>(f2.size()));
        std::ofstream o3(seed_dir / "pkg" / "c.bin", std::ios::binary);
        o3.write(reinterpret_cast<const char*>(f3.data()), static_cast<std::streamsize>(f3.size()));
    }

    // Start seeder session first to get its ephemeral listen port
    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    const std::uint16_t seeder_port = seeder.ListenPort();
    ASSERT_NE(seeder_port, 0U);

    // Embedded loopback HTTP tracker returning seeder endpoint (127.0.0.1:seeder_port)
    auto tracker_sock = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(tracker_sock.has_value());
    ASSERT_TRUE(
        tracker_sock->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(tracker_sock->Listen(16).has_value());
    const auto tracker_ep = tracker_sock->LocalEndpoint();
    ASSERT_TRUE(tracker_ep.has_value());

    std::atomic<bool> stop_tracker{false};
    std::jthread tracker_thread([&](std::stop_token st) {
        (void)tracker_sock->SetNonBlocking(true);
        while (!st.stop_requested() && !stop_tracker.load()) {
            auto acc = tracker_sock->Accept();
            if (acc && acc->has_value()) {
                std::array<std::byte, 2048> req{};
                (void)(*acc)->first.Recv(req);
                std::string compact_peer(6, '\0');
                compact_peer[0] = 127;
                compact_peer[1] = 0;
                compact_peer[2] = 0;
                compact_peer[3] = 1;
                compact_peer[4] = static_cast<char>((seeder_port >> 8U) & 0xFFU);
                compact_peer[5] = static_cast<char>(seeder_port & 0xFFU);

                harbour::BencodeDict resp_dict;
                resp_dict.emplace("interval", harbour::BencodeValue{std::int64_t{30}});
                resp_dict.emplace("complete", harbour::BencodeValue{std::int64_t{1}});
                resp_dict.emplace("incomplete", harbour::BencodeValue{std::int64_t{1}});
                resp_dict.emplace("peers", harbour::BencodeValue{compact_peer});
                const auto body =
                    harbour::EncodeBencode(harbour::BencodeValue{std::move(resp_dict)});

                const std::string hdr = std::format(
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    body.size());
                (void)(*acc)->first.Send(
                    std::as_bytes(std::span<const char>(hdr.data(), hdr.size())));
                (void)(*acc)->first.Send(body);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    });

    // Build .torrent metadata
    constexpr std::uint32_t kPieceLen = 32768U;
    std::vector<std::byte> all_bytes;
    all_bytes.insert(all_bytes.end(), f1.begin(), f1.end());
    all_bytes.insert(all_bytes.end(), f2.begin(), f2.end());
    all_bytes.insert(all_bytes.end(), f3.begin(), f3.end());
    std::string pieces;
    for (std::size_t off = 0; off < all_bytes.size(); off += kPieceLen) {
        const std::size_t len = std::min<std::size_t>(kPieceLen, all_bytes.size() - off);
        const auto d = harbour::Sha1Digest(std::span<const std::byte>(all_bytes.data() + off, len));
        pieces.append(reinterpret_cast<const char*>(d.data()), d.size());
    }
    auto make_entry = [](std::vector<std::string> parts, std::size_t len) {
        harbour::BencodeList plist;
        for (auto& p : parts)
            plist.emplace_back(std::move(p));
        harbour::BencodeDict d;
        d.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(len)});
        d.emplace("path", harbour::BencodeValue{std::move(plist)});
        return harbour::BencodeValue{std::move(d)};
    };
    harbour::BencodeList flist;
    flist.push_back(make_entry({"a.bin"}, f1.size()));
    flist.push_back(make_entry({"sub", "b.bin"}, f2.size()));
    flist.push_back(make_entry({"c.bin"}, f3.size()));

    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("pkg")});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(kPieceLen)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces)});
    info.emplace("files", harbour::BencodeValue{std::move(flist)});

    harbour::BencodeDict root;
    root.emplace("announce", harbour::BencodeValue{
                                 std::format("http://127.0.0.1:{}/announce", tracker_ep->port)});
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    const auto torrent_bytes = harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});

    // Add to seeder and wait until seeder finishes checking existing files
    const auto seed_id = seeder.AddTorrentBytes(torrent_bytes, seed_dir);
    ASSERT_TRUE(seed_id.has_value());
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        bool seeder_ready = false;
        while (!seeder_ready && std::chrono::steady_clock::now() < deadline) {
            const auto snap = seeder.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                seeder_ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(seeder_ready);
    }

    // Start leecher session
    harbour::SessionSettings leech_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.listen_port = 0;
    leech_cfg.enable_dht = false;
    leech_cfg.enable_lsd = false;
    leech_cfg.enable_port_mapping = false;
    leech_cfg.encryption = harbour::EncryptionPolicy::Disable;

    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    const auto leech_id = leecher.AddTorrentBytes(torrent_bytes, leech_dir);
    ASSERT_TRUE(leech_id.has_value());

    bool completed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!completed && std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            const auto& torrent = snap->torrents.front();
            EXPECT_GT(torrent.added_unix_time, 0);
            EXPECT_GE(torrent.completed_unix_time, torrent.added_unix_time);
            EXPECT_GE(torrent.availability, 1.0);
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    EXPECT_TRUE(completed);

    leecher.Stop();
    seeder.Stop();
    stop_tracker.store(true);

    EXPECT_EQ(ReadFileAll(leech_dir / "pkg" / "a.bin"), f1);
    EXPECT_EQ(ReadFileAll(leech_dir / "pkg" / "sub" / "b.bin"), f2);
    EXPECT_EQ(ReadFileAll(leech_dir / "pkg" / "c.bin"), f3);

    std::filesystem::remove_all(root_dir);
}

TEST(LoopbackSwarmIntegrationTest, MagnetSelectOnlyAndDiskWriteFailureHandling) {
    const auto root_dir = std::filesystem::temp_directory_path() / "harbour_bep53_diskerr_test";
    std::filesystem::remove_all(root_dir);
    const auto seed_dir = root_dir / "seed";
    const auto leech_dir = root_dir / "leech";
    const auto err_dir = root_dir / "err_leech";
    std::filesystem::create_directories(seed_dir / "pkg");
    std::filesystem::create_directories(leech_dir);
    std::filesystem::create_directories(err_dir);
    // Block directory creation under err_dir/pkg by placing a regular file at err_dir/pkg
    {
        std::ofstream blocker(err_dir / "pkg", std::ios::binary | std::ios::trunc);
        blocker << "block";
    }

    const auto f1 = MakeDeterministicBytes(40U * 1024U, 0x21U);
    const auto f2 = MakeDeterministicBytes(40U * 1024U, 0x73U);
    {
        std::ofstream o1(seed_dir / "pkg" / "a.bin", std::ios::binary);
        o1.write(reinterpret_cast<const char*>(f1.data()), static_cast<std::streamsize>(f1.size()));
        std::ofstream o2(seed_dir / "pkg" / "b.bin", std::ios::binary);
        o2.write(reinterpret_cast<const char*>(f2.data()), static_cast<std::streamsize>(f2.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "pkg";
    copts.piece_length = 16384U;
    copts.version = harbour::TorrentVersion::V1;
    const auto tbytes_res = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(tbytes_res.has_value());
    const auto meta = harbour::ParseTorrentBytes(*tbytes_res);
    ASSERT_TRUE(meta.has_value());

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(*tbytes_res, seed_dir).has_value());
    const auto seeder_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < seeder_deadline) {
        const auto s = seeder.GetSnapshot();
        if (!s->torrents.empty() && s->torrents[0].state == harbour::TorrentState::Seeding) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    const harbour::Endpoint seeder_ep{harbour::IpAddress::LoopbackV4(), seeder.ListenPort()};
    const std::string magnet_uri = harbour::FormatMagnetUri(
        meta->info_hash, meta->name, {}, std::array{harbour::MagnetFileRange{1U, 1U}});

    // 1. BEP 53 select-only magnet downloads only file 1 and preserves &so=1 in snapshot magnet_uri
    {
        harbour::SessionSettings leech_cfg = seed_cfg;
        leech_cfg.download_dir = leech_dir;
        harbour::Session leecher(leech_cfg);
        ASSERT_TRUE(leecher.Start().has_value());
        const auto id = leecher.AddMagnet(magnet_uri, leech_dir);
        ASSERT_TRUE(id.has_value());
        leecher.AddTorrentPeer(*id, seeder_ep);

        bool seeded = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto snap = leecher.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                EXPECT_NE(snap->torrents[0].magnet_uri.find("so=1"), std::string::npos);
                seeded = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        EXPECT_TRUE(seeded);
        leecher.Stop();
        EXPECT_FALSE(std::filesystem::exists(leech_dir / "pkg" / "a.bin"));
        EXPECT_EQ(ReadFileAll(leech_dir / "pkg" / "b.bin"), f2);
    }

    // 2. Unwritable target directory triggers DiskWriteResult failure -> TorrentState::Error
    {
        harbour::SessionSettings err_cfg = seed_cfg;
        err_cfg.download_dir = err_dir;
        err_cfg.disk_cache_bytes = 16384U;
        harbour::Session leecher(err_cfg);
        ASSERT_TRUE(leecher.Start().has_value());
        const auto id = leecher.AddTorrentBytes(*tbytes_res, err_dir);
        ASSERT_TRUE(id.has_value());
        leecher.AddTorrentPeer(*id, seeder_ep);

        bool errored = false;
        int last_state = -1;
        std::string last_err;
        std::size_t last_peers = 0U;
        std::uint64_t last_dl = 0ULL;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto snap = leecher.GetSnapshot();
            if (!snap->torrents.empty()) {
                last_state = static_cast<int>(snap->torrents[0].state);
                last_err = snap->torrents[0].error_message;
                last_peers = snap->torrents[0].peers.size();
                last_dl = snap->torrents[0].downloaded_bytes;
                if (snap->torrents[0].state == harbour::TorrentState::Error) {
                    EXPECT_FALSE(snap->torrents[0].error_message.empty());
                    errored = true;
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        EXPECT_TRUE(errored) << "last_state=" << last_state << " peers=" << last_peers
                             << " dl=" << last_dl << " err=" << last_err;
        leecher.Stop();
    }

    seeder.Stop();
    std::filesystem::remove_all(root_dir);
}
