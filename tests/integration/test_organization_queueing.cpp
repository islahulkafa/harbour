#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "platform/socket.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"

namespace {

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

TEST(OrganizationQueueingIntegrationTest, EnforcesQueueLimitsReordersAndRelocatesCategory) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_org_queue_integ";
    const auto dl_dir = root / "downloads";
    const auto cat_dir = root / "movies";
    const auto state_dir = root / "state";
    const auto src_dir = root / "sources";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(cat_dir);
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(src_dir);

    auto make_torrent = [&](const std::string& name, std::uint8_t byte_val) {
        const auto p = src_dir / name;
        std::ofstream out(p, std::ios::binary);
        std::vector<char> buf(32768U, static_cast<char>(byte_val));
        out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
        out.close();
        harbour::TorrentCreateOptions opts;
        opts.source_path = p;
        opts.piece_length = 16384U;
        auto built = harbour::CreateTorrentBytes(opts);
        EXPECT_TRUE(built.has_value());
        return built.value_or(std::vector<std::byte>{});
    };

    const auto t1_bytes = make_torrent("one.bin", 1);
    const auto t2_bytes = make_torrent("two.bin", 2);
    const auto t3_bytes = make_torrent("three.bin", 3);

    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        cfg.queue.enabled = true;
        cfg.queue.max_active_downloads = 1U;
        cfg.queue.max_active_seeds = 1U;
        cfg.queue.max_active_total = 1U;
        cfg.categories = {harbour::CategoryConfig{"Movies", cat_dir}};

        harbour::Session session(cfg);
        ASSERT_TRUE(session.Start().has_value());

        auto id1 = session.AddTorrentBytes(t1_bytes, dl_dir);
        auto id2 = session.AddTorrentBytes(t2_bytes, dl_dir);
        auto id3 = session.AddTorrentBytes(t3_bytes, dl_dir);
        ASSERT_TRUE(id1.has_value() && id2.has_value() && id3.has_value());

        auto find_state = [&](harbour::TorrentId id, std::uint32_t& qpos) {
            const auto snap = session.GetSnapshot();
            for (const auto& t : snap->torrents) {
                if (t.id == id) {
                    qpos = t.queue_position;
                    return std::optional<harbour::TorrentState>{t.state};
                }
            }
            return std::optional<harbour::TorrentState>{};
        };

        bool queue_ok = false;
        const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl) {
            std::uint32_t q1 = 0, q2 = 0, q3 = 0;
            const auto s1 = find_state(*id1, q1);
            const auto s2 = find_state(*id2, q2);
            const auto s3 = find_state(*id3, q3);
            if (s1 == harbour::TorrentState::Downloading && s2 == harbour::TorrentState::Queued &&
                s3 == harbour::TorrentState::Queued && q1 == 1U && q2 == 2U && q3 == 3U) {
                queue_ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(queue_ok);

        session.MoveTorrentQueue(*id3, harbour::QueueMove::Top);
        session.AddTorrentTag(*id3, "hd");

        bool promoted = false;
        const auto dl2 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl2) {
            std::uint32_t q1 = 0, q3 = 0;
            const auto s1 = find_state(*id1, q1);
            const auto s3 = find_state(*id3, q3);
            if (s3 == harbour::TorrentState::Downloading && s1 == harbour::TorrentState::Queued &&
                q3 == 1U) {
                promoted = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(promoted);

        // Assign category with custom save path -> auto-relocates storage
        std::filesystem::copy_file(src_dir / "three.bin", dl_dir / "three.bin",
                                   std::filesystem::copy_options::overwrite_existing);
        session.SetTorrentCategory(*id3, "Movies");
        bool relocated = false;
        const auto dl3 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl3) {
            const auto snap = session.GetSnapshot();
            for (const auto& t : snap->torrents) {
                if (t.id == *id3 && t.category == "Movies" &&
                    std::filesystem::path(t.save_path) == cat_dir &&
                    std::filesystem::exists(cat_dir / "three.bin")) {
                    relocated = true;
                    break;
                }
            }
            if (relocated)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(relocated);
        session.Stop();
    }

    // Verify category, tags, and queue position survive restart
    {
        harbour::SessionSettings cfg;
        cfg.download_dir = dl_dir;
        cfg.state_dir = state_dir;
        cfg.listen_port = 0;
        cfg.enable_dht = false;
        cfg.enable_lsd = false;
        cfg.enable_port_mapping = false;
        harbour::Session session(cfg);
        ASSERT_TRUE(session.Start().has_value());

        bool restored = false;
        const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl) {
            const auto snap = session.GetSnapshot();
            for (const auto& t : snap->torrents) {
                if (t.name == "three.bin" && t.category == "Movies" && !t.tags.empty() &&
                    t.tags[0] == "hd" && t.queue_position == 1U) {
                    restored = true;
                    break;
                }
            }
            if (restored)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(restored);
        session.Stop();
    }

    std::filesystem::remove_all(root);
}

TEST(OrganizationQueueingIntegrationTest, SeedsNewlyCreatedTorrentOverLoopback) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_create_seed_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir / "pkg");
    std::filesystem::create_directories(leech_dir);

    std::vector<std::byte> payload(65536U);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>((i * 29U) & 0xFFU);
    }
    {
        std::ofstream out(seed_dir / "pkg" / "data.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;
    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    const std::uint16_t seed_port = seeder.ListenPort();

    auto tracker_sock = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(tracker_sock.has_value());
    ASSERT_TRUE(
        tracker_sock->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(tracker_sock->Listen(8).has_value());
    const auto tr_ep = tracker_sock->LocalEndpoint();
    ASSERT_TRUE(tr_ep.has_value());
    (void)tracker_sock->SetNonBlocking(true);

    std::atomic<bool> stop_tr{false};
    std::jthread tr_thread([&](std::stop_token st) {
        while (!st.stop_requested() && !stop_tr.load()) {
            auto acc = tracker_sock->Accept();
            if (acc && acc->has_value()) {
                (void)(*acc)->first.SetNonBlocking(false);
                std::array<std::byte, 1024> req{};
                (void)(*acc)->first.Recv(req);
                std::string cp(6, '\0');
                cp[0] = 127;
                cp[3] = 1;
                cp[4] = static_cast<char>((seed_port >> 8U) & 0xFFU);
                cp[5] = static_cast<char>(seed_port & 0xFFU);
                harbour::BencodeDict d;
                d.emplace("interval", harbour::BencodeValue{std::int64_t{1}});
                d.emplace("peers", harbour::BencodeValue{cp});
                const auto body = harbour::EncodeBencode(harbour::BencodeValue{std::move(d)});
                const std::string hdr = std::format(
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    body.size());
                (void)(*acc)->first.Send(std::as_bytes(std::span<const char>(hdr)));
                (void)(*acc)->first.Send(body);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    });

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "pkg";
    copts.tracker_tiers = {{std::format("http://127.0.0.1:{}/announce", tr_ep->port)}};
    copts.piece_length = 16384U;
    auto created = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(created.has_value());

    ASSERT_TRUE(seeder.AddTorrentBytes(*created, seed_dir).has_value());
    const auto seed_dl = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < seed_dl) {
        const auto ssnap = seeder.GetSnapshot();
        if (!ssnap->torrents.empty() &&
            ssnap->torrents[0].state == harbour::TorrentState::Seeding) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(*created, leech_dir).has_value());

    bool done = false;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < dl) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(done);

    leecher.Stop();
    seeder.Stop();
    stop_tr.store(true);
    EXPECT_EQ(ReadFileAll(leech_dir / "pkg" / "data.bin"), payload);
    std::filesystem::remove_all(root);
}

TEST(OrganizationQueueingIntegrationTest, AutoTmmRelocatesOnCategoryEditAndDisablesOnManualMove) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_autotmm_integ";
    const auto dl_dir = root / "downloads";
    const auto cat_v1_dir = root / "movies_v1";
    const auto cat_v2_dir = root / "movies_v2";
    const auto manual_dir = root / "manual_dir";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(cat_v1_dir);
    std::filesystem::create_directories(cat_v2_dir);
    std::filesystem::create_directories(manual_dir);

    std::vector<std::byte> payload(32768U, std::byte{0x5A});
    {
        std::ofstream out(dl_dir / "auto.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = dl_dir / "auto.bin";
    copts.piece_length = 16384U;
    auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings cfg;
    cfg.download_dir = dl_dir;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.default_auto_tmm = true;
    cfg.categories = {harbour::CategoryConfig{"Movies", cat_v1_dir}};

    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());

    auto tid = session.AddTorrentBytes(*torrent, {}, {}, "Movies", true);
    ASSERT_TRUE(tid.has_value());

    auto wait_path = [&](const std::filesystem::path& expected_dir, bool expected_tmm) {
        const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl) {
            const auto snap = session.GetSnapshot();
            for (const auto& t : snap->torrents) {
                if (t.id == *tid && t.auto_tmm == expected_tmm &&
                    std::filesystem::path(t.save_path) == expected_dir) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };

    ASSERT_TRUE(wait_path(cat_v1_dir, true));

    // Wait for initial check to finish before moving
    {
        const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < dl) {
            const auto snap = session.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state != harbour::TorrentState::Checking) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    // Editing category save_path relocates Auto-TMM torrent to movies_v2
    session.AddCategory(harbour::CategoryConfig{"Movies", cat_v2_dir});
    EXPECT_TRUE(wait_path(cat_v2_dir, true));

    // Removing category relocates Auto-TMM torrent back to global download_dir
    session.RemoveCategory("Movies");
    EXPECT_TRUE(wait_path(dl_dir, true));

    // Manual MoveStorage disables Auto-TMM so subsequent category changes leave it in manual_dir
    session.MoveStorage(*tid, manual_dir);
    EXPECT_TRUE(wait_path(manual_dir, false));

    session.AddCategory(harbour::CategoryConfig{"Movies", cat_v1_dir});
    session.SetTorrentCategory(*tid, "Movies");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_TRUE(wait_path(manual_dir, false));

    session.Stop();
    std::filesystem::remove_all(root);
}
