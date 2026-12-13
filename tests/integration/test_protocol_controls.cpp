#include <gtest/gtest.h>

#include <atomic>
#include <charconv>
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

std::vector<std::byte> MakeBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 37U + (i >> 3U)) & 0xFFU);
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

bool WaitUntilSeeding(harbour::Session& session, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

} // namespace

TEST(ProtocolControlsIntegrationTest, DownloadsMultiFileTorrentViaBep19WebSeed) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_webseed_integ";
    const auto srv_dir = root / "web";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(srv_dir / "bundle");
    std::filesystem::create_directories(dl_dir);

    const auto f1 = MakeBytes(40000U, 5);
    const auto f2 = MakeBytes(35000U, 9);
    {
        std::ofstream o1(srv_dir / "bundle" / "part1.bin", std::ios::binary);
        o1.write(reinterpret_cast<const char*>(f1.data()), static_cast<std::streamsize>(f1.size()));
        std::ofstream o2(srv_dir / "bundle" / "part2.bin", std::ios::binary);
        o2.write(reinterpret_cast<const char*>(f2.data()), static_cast<std::streamsize>(f2.size()));
    }

    auto srv = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(srv.has_value());
    ASSERT_TRUE(srv->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(srv->Listen(16).has_value());
    const auto srv_ep = srv->LocalEndpoint();
    ASSERT_TRUE(srv_ep.has_value());
    (void)srv->SetNonBlocking(true);

    std::atomic<bool> stop_srv{false};
    std::jthread http_thread([&](std::stop_token st) {
        while (!st.stop_requested() && !stop_srv.load()) {
            auto acc = srv->Accept();
            if (!acc || !acc->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            auto& sock = (*acc)->first;
            (void)sock.SetNonBlocking(false);
            std::string req;
            std::array<char, 2048> buf{};
            auto r = sock.Recv(std::as_writable_bytes(std::span<char>(buf)));
            if (!r || r->bytes == 0U)
                continue;
            req.assign(buf.data(), r->bytes);

            const std::size_t sp1 = req.find(' ');
            const std::size_t sp2 = req.find(' ', sp1 + 1U);
            if (sp1 == std::string::npos || sp2 == std::string::npos)
                continue;
            const std::string target = req.substr(sp1 + 1U, sp2 - sp1 - 1U);
            const std::vector<std::byte>& file_data =
                (target.find("part1.bin") != std::string::npos) ? f1 : f2;

            std::size_t r_start = 0;
            std::size_t r_end = file_data.size() - 1U;
            bool is_range = false;
            if (const std::size_t rp = req.find("Range: bytes="); rp != std::string::npos) {
                const std::size_t start_pos = rp + 13U;
                const std::size_t dash = req.find('-', start_pos);
                const std::size_t eol = req.find("\r\n", dash);
                if (dash != std::string::npos && eol != std::string::npos) {
                    (void)std::from_chars(req.data() + start_pos, req.data() + dash, r_start);
                    (void)std::from_chars(req.data() + dash + 1U, req.data() + eol, r_end);
                    is_range = true;
                }
            }
            r_end = std::min(r_end, file_data.size() - 1U);
            const std::size_t len = (r_end >= r_start) ? (r_end - r_start + 1U) : 0U;
            const std::string hdr =
                is_range ? std::format(
                               "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {}-{}/{}\r\n"
                               "Content-Length: {}\r\nConnection: close\r\n\r\n",
                               r_start, r_end, file_data.size(), len)
                         : std::format(
                               "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                               file_data.size());
            (void)sock.Send(std::as_bytes(std::span<const char>(hdr)));
            if (len > 0U) {
                (void)sock.Send(std::span<const std::byte>(file_data.data() + r_start, len));
            }
        }
    });

    harbour::TorrentCreateOptions copts;
    copts.source_path = srv_dir / "bundle";
    copts.piece_length = 16384U;
    copts.web_seeds = {std::format("http://127.0.0.1:{}/", srv_ep->port)};
    auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings cfg;
    cfg.download_dir = dl_dir;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());
    ASSERT_TRUE(session.AddTorrentBytes(*torrent, dl_dir).has_value());

    const bool seeded = WaitUntilSeeding(session, std::chrono::seconds(15));
    if (!seeded) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() && !snap->torrents[0].web_seeds.empty()) {
            ADD_FAILURE() << "WebSeed status: " << snap->torrents[0].web_seeds[0].status;
        }
    }
    EXPECT_TRUE(seeded);
    session.Stop();
    stop_srv.store(true);

    EXPECT_EQ(ReadFileAll(dl_dir / "bundle" / "part1.bin"), f1);
    EXPECT_EQ(ReadFileAll(dl_dir / "bundle" / "part2.bin"), f2);
    std::filesystem::remove_all(root);
}

TEST(ProtocolControlsIntegrationTest, ScrapesHttpTrackerForPausedTorrent) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_it_scrape";
    const auto payload_dir = root / "payload";
    const auto state_dir = root / "state";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(payload_dir);
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(dl_dir);

    {
        std::ofstream out(payload_dir / "sample.bin", std::ios::binary);
        const std::vector<std::byte> payload(16384U, std::byte{0x5A});
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(4).has_value());
    const auto ep = listener->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    harbour::TorrentCreateOptions opts;
    opts.source_path = payload_dir / "sample.bin";
    opts.version = harbour::TorrentVersion::V1;
    opts.piece_length = 16384U;
    opts.tracker_tiers = {{std::format("http://127.0.0.1:{}/announce", ep->port)}};
    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(meta.has_value());

    const std::string ih_str(reinterpret_cast<const char*>(meta->info_hash.data()),
                             meta->info_hash.size());
    const std::string scrape_body =
        "d5:filesd20:" + ih_str + "d8:completei23e10:downloadedi77e10:incompletei9eeee";
    const std::string raw_http =
        "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(scrape_body.size()) + "\r\n\r\n" +
        scrape_body;

    std::atomic<bool> scrape_served{false};
    std::jthread server([&listener, &raw_http, &scrape_served](std::stop_token st) {
        while (!st.stop_requested()) {
            auto acc = listener->Accept();
            if (!acc || !acc->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            std::array<std::byte, 1024> req_buf{};
            auto rd = (*acc)->first.Recv(req_buf);
            if (rd && rd->bytes > 0U) {
                const std::string req_text(reinterpret_cast<const char*>(req_buf.data()),
                                           rd->bytes);
                if (req_text.find("GET /scrape?") != std::string::npos) {
                    (void)(*acc)->first.Send(std::as_bytes(std::span<const char>(raw_http)));
                    scrape_served.store(true);
                    return;
                }
            }
        }
    });

    harbour::SessionSettings cfg;
    cfg.listen_port = 0;
    cfg.state_dir = state_dir;
    cfg.download_dir = dl_dir;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    harbour::Session sess(cfg);
    ASSERT_TRUE(sess.Start().has_value());

    auto tid = sess.AddTorrentBytes(*torrent_bytes, dl_dir);
    ASSERT_TRUE(tid.has_value());
    sess.PauseTorrent(*tid);
    sess.ForceScrape(*tid);

    bool observed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = sess.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].has_swarm_counts) {
            EXPECT_EQ(snap->torrents[0].total_seeders, 23U);
            EXPECT_EQ(snap->torrents[0].total_leechers, 9U);
            ASSERT_EQ(snap->torrents[0].trackers.size(), 1U);
            EXPECT_TRUE(snap->torrents[0].trackers[0].has_scrape);
            EXPECT_EQ(snap->torrents[0].trackers[0].completed, 77U);
            observed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    server.request_stop();
    (void)listener->Close();
    sess.Stop();

    EXPECT_TRUE(scrape_served.load());
    EXPECT_TRUE(observed);
    std::filesystem::remove_all(root);
}

TEST(ProtocolControlsIntegrationTest, EnforcesPerTorrentRateLimitManualPeerAndPersistentBan) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_controls_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    const auto state_dir = root / "seed_state";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);
    std::filesystem::create_directories(state_dir);

    const auto payload = MakeBytes(96000U, 17);
    {
        std::ofstream out(seed_dir / "limited.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "limited.bin";
    copts.piece_length = 16384U;
    auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.state_dir = state_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;
    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));
    const std::uint16_t seed_port = seeder.ListenPort();

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.state_dir.clear();
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    auto lid = leecher.AddTorrentBytes(*torrent, leech_dir);
    ASSERT_TRUE(lid.has_value());

    // Set per-torrent rate limit + runtime tracker + manual peer
    leecher.SetTorrentRateLimits(*lid, 256ULL * 1024ULL, 128ULL * 1024ULL);
    leecher.SetTorrentTrackers(*lid, {{"http://127.0.0.1:1/announce"}});
    leecher.AddTorrentPeer(*lid, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), seed_port});

    EXPECT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(15)));
    {
        const auto snap = leecher.GetSnapshot();
        ASSERT_FALSE(snap->torrents.empty());
        EXPECT_EQ(snap->torrents[0].download_limit_bps, 256ULL * 1024ULL);
        EXPECT_EQ(snap->torrents[0].upload_limit_bps, 128ULL * 1024ULL);
        ASSERT_EQ(snap->torrents[0].trackers.size(), 1U);
        EXPECT_EQ(snap->torrents[0].trackers[0].url, "http://127.0.0.1:1/announce");
    }
    EXPECT_EQ(ReadFileAll(leech_dir / "limited.bin"), payload);

    // Ban 127.0.0.1 on seeder and verify persistence across SaveAllState / reload
    seeder.BanPeerIp("127.0.0.1");
    bool banned_seen = false;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < dl) {
        const auto snap = seeder.GetSnapshot();
        if (snap->banned_peer_count == 1U && snap->ip_filter_rules >= 1U) {
            banned_seen = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(banned_seen);

    leecher.Stop();
    seeder.Stop();

    // Reload settings.dat and verify banned_ips persisted
    {
        std::ifstream sin(state_dir / "settings.dat", std::ios::binary | std::ios::ate);
        ASSERT_TRUE(sin.good());
        const auto ssz = static_cast<std::size_t>(sin.tellg());
        sin.seekg(0);
        std::vector<std::byte> sbytes(ssz);
        sin.read(reinterpret_cast<char*>(sbytes.data()), static_cast<std::streamsize>(ssz));
        auto reloaded = harbour::DecodeSettings(sbytes);
        ASSERT_TRUE(reloaded.has_value());
        ASSERT_EQ(reloaded->banned_ips.size(), 1U);
        EXPECT_EQ(reloaded->banned_ips[0], "127.0.0.1");
    }

    std::filesystem::remove_all(root);
}

TEST(ProtocolControlsIntegrationTest, TransfersTorrentUsingBep6FastExtensionOverLoopback) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_bep6_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeBytes(16384U * 4U, 91);
    {
        std::ofstream out(seed_dir / "fast.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "fast.bin";
    copts.piece_length = 16384U;
    auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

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
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    auto lid = leecher.AddTorrentBytes(*torrent, leech_dir);
    ASSERT_TRUE(lid.has_value());
    leecher.AddTorrentPeer(*lid,
                           harbour::Endpoint{harbour::IpAddress::LoopbackV4(), seeder.ListenPort()});

    EXPECT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(10)));

    leecher.Stop();
    seeder.Stop();
    std::filesystem::remove_all(root);
}
