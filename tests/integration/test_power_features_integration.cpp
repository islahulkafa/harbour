#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "platform/socket.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::vector<std::byte> MakePatternBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 29U + (i >> 4U)) & 0xFFU);
    }
    return out;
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

std::string TorznabFixtureBody(std::string_view request) {
    if (request.starts_with("GET /feed "))
        return R"(<rss><channel><title>Local feed</title><item><title>RSS sample</title>)"
               R"(<guid>rss-sample</guid><enclosure url="/downloads/rss" type="application/x-bittorrent"/>)"
               R"(</item></channel></rss>)";
    if (!request.contains("&apikey=fixture-key"))
        return {};
    if (request.contains("?t=caps"))
        return R"(<caps><categories><category id="8000" name="Other"/></categories></caps>)";
    if (request.contains("?t=search") && request.contains("&q=denied"))
        return R"(<rss><channel><item><title>Restricted sample</title>)"
               R"(<enclosure url="/downloads/denied?apikey=fixture-secret"/>)"
               R"(</item></channel></rss>)";
    if (!request.contains("?t=search") || !request.contains("&q=public%20domain") ||
        !request.contains("&cat=8000"))
        return {};
    const int seeders = request.starts_with("GET /first?") ? 3 : 9;
    return std::format(
        R"(<rss xmlns:torznab="http://torznab.com/schemas/2015/feed"><channel><item>)"
        R"(<title>Sample</title><guid>sample</guid>)"
        R"(<enclosure url="/downloads/entry" type="application/x-bittorrent"/>)"
        R"(<torznab:attr name="infohash" value="123456789abcdef0123456789abcdef012345678"/>)"
        R"(<torznab:attr name="seeders" value="{}"/></item></channel></rss>)",
        seeders);
}

void ServeTorznabClient(harbour::NativeSocket client, std::stop_token stop) {
    using namespace std::chrono_literals;
    if (!client.SetNonBlocking(true))
        return;
    const auto deadline = std::chrono::steady_clock::now() + 1s;
    std::string request;
    std::byte buffer[2048];
    while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline &&
           request.size() < 8192 && !request.contains("\r\n\r\n")) {
        const auto read = client.Recv(buffer);
        if (!read || read->closed)
            return;
        if (read->would_block)
            std::this_thread::sleep_for(2ms);
        else
            request.append(reinterpret_cast<const char*>(buffer), read->bytes);
    }
    if (!request.contains("\r\n\r\n"))
        return;
    const auto line = std::string_view(request).substr(0, request.find("\r\n"));
    const auto body = TorznabFixtureBody(line);
    std::string response;
    if (line.starts_with("GET /downloads/denied?")) {
        response = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
    } else if (line.starts_with("GET /downloads/entry ")) {
        response = "HTTP/1.1 302 Found\r\nLocation: final\r\nContent-Length: 0\r\n\r\n";
    } else if (line.starts_with("GET /downloads/final ")) {
        response = "HTTP/1.1 302 Found\r\n"
                   "Location: magnet:?xt=urn:btih:123456789abcdef0123456789abcdef012345678\r\n"
                   "Content-Length: 0\r\n\r\n";
    } else if (line.starts_with("GET /downloads/rss ")) {
        response = "HTTP/1.1 302 Found\r\n"
                   "Location: magnet:?xt=urn:btih:223456789abcdef0123456789abcdef012345678"
                   "&dn=RSS%20magnet\r\n"
                   "Content-Length: 0\r\n\r\n";
    } else {
        response = std::format("HTTP/1.1 {}\r\nContent-Type: application/xml\r\n"
                               "Content-Length: {}\r\nConnection: close\r\n\r\n{}",
                               body.empty() ? "400 Bad Request" : "200 OK", body.size(), body);
    }
    auto remaining = std::as_bytes(std::span(response));
    while (!remaining.empty() && !stop.stop_requested() &&
           std::chrono::steady_clock::now() < deadline) {
        const auto sent = client.Send(remaining);
        if (!sent || sent->closed)
            return;
        if (sent->would_block)
            std::this_thread::sleep_for(2ms);
        else
            remaining = remaining.subspan(sent->bytes);
    }
}

} // namespace

TEST(PowerFeaturesIntegrationTest, DownloadsTorznabAndRssResultsThroughMagnetRedirects) {
    using namespace std::chrono_literals;
    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener);
    ASSERT_TRUE(listener->Bind({harbour::IpAddress::LoopbackV4(), 0}));
    ASSERT_TRUE(listener->Listen(4));
    ASSERT_TRUE(listener->SetNonBlocking(true));
    const auto endpoint = listener->LocalEndpoint();
    ASSERT_TRUE(endpoint);
    std::jthread server([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            auto accepted = listener->Accept();
            if (!accepted)
                return;
            if (*accepted)
                ServeTorznabClient(std::move((*accepted)->first), stop);
            else
                std::this_thread::sleep_for(2ms);
        }
    });

    const auto root = std::filesystem::temp_directory_path() /
                      std::format("harbour-native-torznab-{}", endpoint->port);
    ASSERT_TRUE(std::filesystem::create_directory(root));
    struct TempDirectory {
        const std::filesystem::path& path;
        ~TempDirectory() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    harbour::SessionSettings config;
    config.state_dir = root;
    config.download_dir = root;
    config.listen_port = 0;
    config.enable_dht = config.enable_lsd = config.enable_port_mapping = false;
    harbour::Session session(config);
    ASSERT_TRUE(session.Start());

    const auto wait_for = [&](auto predicate) -> std::shared_ptr<const harbour::SessionSnapshot> {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline) {
            auto snapshot = session.GetSnapshot();
            if (predicate(*snapshot))
                return snapshot;
            std::this_thread::sleep_for(20ms);
        }
        return {};
    };
    for (const std::string_view name : {"first", "second"}) {
        harbour::TorznabIndexerConfig indexer;
        indexer.name = name;
        indexer.url = std::format("http://127.0.0.1:{}/{}", endpoint->port, name);
        indexer.api_key = "fixture-key";
        session.UpsertSearchIndexer(std::move(indexer));
    }
    const auto configured = wait_for([](const auto& snap) { return snap.search.indexers.size() == 2; });
    ASSERT_TRUE(configured);
    const auto& indexers = configured->search.indexers;
    EXPECT_NE(indexers[0].id, indexers[1].id);
    for (const auto& indexer : indexers) {
        EXPECT_EQ(indexer.id.size(), 32U);
        EXPECT_EQ(indexer.id.find_first_not_of("0123456789abcdef"), std::string::npos);
        session.TestSearchIndexer(indexer.id);
    }
    const auto tested = wait_for([](const auto& snap) {
        return !snap.search.indexers[0].last_status.empty() &&
               !snap.search.indexers[1].last_status.empty();
    });
    ASSERT_TRUE(tested);
    for (const auto& indexer : tested->search.indexers) {
        EXPECT_EQ(indexer.last_status, "OK");
        ASSERT_EQ(indexer.categories.size(), 1U);
        EXPECT_EQ(indexer.categories.front().id, 8000U);
    }

    session.StartTorznabSearch("public domain", "8000");
    const auto searched = wait_for([](const auto& snap) {
        return snap.search.active_query == "public domain" && !snap.search.searching;
    });
    ASSERT_TRUE(searched);
    EXPECT_EQ(searched->search.status, "Search complete");
    ASSERT_EQ(searched->search.results.size(), 1U);
    const auto& result = searched->search.results.front();
    EXPECT_EQ(result.title, "Sample");
    EXPECT_EQ(result.seeders, 9U);
    session.DownloadSearchResult(result.id, {}, true);
    const auto added = wait_for([](const auto& snap) { return !snap.torrents.empty(); });
    EXPECT_TRUE(added);
    if (added) {
        ASSERT_EQ(added->torrents.size(), 1U);
        EXPECT_EQ(added->torrents.front().state, harbour::TorrentState::Paused);
    }

    const auto feed_url = std::format("http://127.0.0.1:{}/feed", endpoint->port);
    session.AddRssFeed(feed_url, 60);
    ASSERT_TRUE(wait_for([](const auto& snap) {
        return !snap.rss.feeds.empty() && !snap.rss.feeds.front().articles.empty();
    }));
    session.DownloadRssArticle(feed_url, "rss-sample");
    const auto rss_added = wait_for([](const auto& snap) {
        for (const auto& torrent : snap.torrents) {
            if (torrent.name == "RSS magnet")
                return true;
        }
        return false;
    });
    EXPECT_TRUE(rss_added);

    session.StartTorznabSearch("denied", {}, {indexers[0].id});
    const auto denied = wait_for([](const auto& snap) {
        return snap.search.active_query == "denied" && !snap.search.searching;
    });
    ASSERT_TRUE(denied);
    ASSERT_EQ(denied->search.results.size(), 1U);
    session.DownloadSearchResult(denied->search.results.front().id);
    const auto failed = wait_for([](const auto& snap) {
        return snap.search.status.starts_with("Download failed");
    });
    ASSERT_TRUE(failed);
    EXPECT_NE(failed->search.status.find("HTTP 403"), std::string::npos);
    EXPECT_EQ(failed->search.status.find("fixture-secret"), std::string::npos);
}

TEST(PowerFeaturesIntegrationTest, SuperSeedsAcrossLoopbackSwarmWithRedistribution) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_superseed_integ";
    const auto seed_dir = root / "seed";
    const auto leech1_dir = root / "leech1";
    const auto leech2_dir = root / "leech2";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech1_dir);
    std::filesystem::create_directories(leech2_dir);

    const auto payload = MakePatternBytes(16384U * 4U, 17U);
    {
        std::ofstream out(seed_dir / "pack.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "pack.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 16384U;
    auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value()) << torrent_bytes.error().message;

    harbour::SessionSettings s_cfg;
    s_cfg.listen_port = 0;
    s_cfg.enable_dht = false;
    s_cfg.enable_lsd = false;
    s_cfg.enable_port_mapping = false;
    s_cfg.download_dir = seed_dir;
    harbour::Session seeder(s_cfg);
    ASSERT_TRUE(seeder.Start().has_value());

    harbour::SessionSettings l1_cfg = s_cfg;
    l1_cfg.download_dir = leech1_dir;
    harbour::Session leech1(l1_cfg);
    ASSERT_TRUE(leech1.Start().has_value());

    harbour::SessionSettings l2_cfg = s_cfg;
    l2_cfg.download_dir = leech2_dir;
    harbour::Session leech2(l2_cfg);
    ASSERT_TRUE(leech2.Start().has_value());

    auto sid = seeder.AddTorrentBytes(*torrent_bytes, seed_dir);
    ASSERT_TRUE(sid.has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(5)));
    seeder.SetSuperSeeding(*sid, true);

    auto l1id = leech1.AddTorrentBytes(*torrent_bytes, leech1_dir);
    ASSERT_TRUE(l1id.has_value());

    auto l2id = leech2.AddTorrentBytes(*torrent_bytes, leech2_dir);
    ASSERT_TRUE(l2id.has_value());

    const auto s_port = seeder.ListenPort();
    const auto l1_port = leech1.ListenPort();
    ASSERT_NE(s_port, 0U);
    ASSERT_NE(l1_port, 0U);

    // Connect both leechers to the super-seeder AND to each other so HAVE redistributions unlock
    // offers.
    leech1.AddTorrentPeer(*l1id, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), s_port});
    leech2.AddTorrentPeer(*l2id, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), s_port});
    leech2.AddTorrentPeer(*l2id, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), l1_port});

    EXPECT_TRUE(WaitUntilSeeding(leech1, std::chrono::seconds(15)));
    EXPECT_TRUE(WaitUntilSeeding(leech2, std::chrono::seconds(15)));

    seeder.Stop();
    leech1.Stop();
    leech2.Stop();
    std::filesystem::remove_all(root);
}

TEST(PowerFeaturesIntegrationTest, RenamesTorrentAndFileAndExportsTorrentFromMagnet) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_rename_export_integ";
    const auto seed_dir = root / "seed";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(dl_dir);

    const auto payload = MakePatternBytes(16384U * 2U, 42U);
    {
        std::ofstream out(seed_dir / "movie.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "movie.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 16384U;
    auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes).value();

    harbour::SessionSettings cfg;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.download_dir = seed_dir;
    harbour::Session seeder(cfg);
    ASSERT_TRUE(seeder.Start().has_value());

    auto sid = seeder.AddTorrentBytes(*torrent_bytes, seed_dir);
    ASSERT_TRUE(sid.has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(5)));

    cfg.download_dir = dl_dir;
    harbour::Session leecher(cfg);
    ASSERT_TRUE(leecher.Start().has_value());

    const std::string magnet_uri =
        std::format("magnet:?xt=urn:btih:{}&dn=Initial+Magnet+Name&x.pe=127.0.0.1:{}",
                    meta.InfoHashHex(), seeder.ListenPort());
    auto lid = leecher.AddMagnet(magnet_uri, dl_dir);
    ASSERT_TRUE(lid.has_value());
    leecher.SetFirstLastPiecePriority(*lid, true);

    ASSERT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(15)));

    // Export .torrent from magnet-bootstrapped session
    auto exported = leecher.ExportTorrentBytes(*lid);
    ASSERT_TRUE(exported.has_value()) << exported.error().message;
    auto reparsed = harbour::ParseTorrentBytes(*exported);
    ASSERT_TRUE(reparsed.has_value());
    EXPECT_EQ(reparsed->info_hash_v1, meta.info_hash_v1);

    // Display rename + on-disk file rename
    leecher.RenameTorrent(*lid, "Custom Title");
    leecher.RenameTorrentFile(*lid, 0, "renamed_folder/final_movie.bin");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool observed = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].name == "Custom Title" &&
            !snap->torrents[0].files.empty() &&
            snap->torrents[0].files[0].relative_path == "renamed_folder/final_movie.bin") {
            observed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(observed);
    EXPECT_TRUE(std::filesystem::exists(dl_dir / "renamed_folder" / "final_movie.bin"));
    EXPECT_FALSE(std::filesystem::exists(dl_dir / "movie.bin"));

    seeder.Stop();
    leecher.Stop();
    std::filesystem::remove_all(root);
}

TEST(PowerFeaturesIntegrationTest, PersistsLifetimeStatsAcrossSessionRestarts) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_stats_persist_integ";
    const auto seed_dir = root / "seed";
    const auto dl_dir = root / "dl";
    const auto state_dir = root / "state";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(state_dir);

    const auto payload = MakePatternBytes(98304U, 61);
    {
        std::ofstream out(seed_dir / "stats.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "stats.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 32768U;
    auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value());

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
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = dl_dir;
    leech_cfg.state_dir = state_dir;

    std::uint64_t first_dl = 0;
    {
        harbour::Session leecher(leech_cfg);
        ASSERT_TRUE(leecher.Start().has_value());
        auto lid = leecher.AddTorrentBytes(*torrent_bytes, dl_dir);
        ASSERT_TRUE(lid.has_value());
        leecher.AddTorrentPeer(
            *lid, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), seeder.ListenPort()});
        ASSERT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(10)));
        const auto snap = leecher.GetSnapshot();
        EXPECT_GE(snap->global_stats.session_downloaded_bytes, payload.size());
        EXPECT_EQ(snap->global_stats.all_time_downloaded_bytes,
                  snap->global_stats.session_downloaded_bytes);
        EXPECT_EQ(snap->global_stats.session_count, 1ULL);
        first_dl = snap->global_stats.all_time_downloaded_bytes;
        leecher.Stop();
    }

    EXPECT_TRUE(std::filesystem::exists(state_dir / "stats.dat"));

    // Restart session with same state_dir -> all_time_downloaded persists while session_downloaded
    // starts at 0
    {
        harbour::Session leecher2(leech_cfg);
        ASSERT_TRUE(leecher2.Start().has_value());
        const auto snap2 = leecher2.GetSnapshot();
        EXPECT_EQ(snap2->global_stats.all_time_downloaded_bytes, first_dl);
        EXPECT_EQ(snap2->global_stats.session_downloaded_bytes, 0ULL);
        EXPECT_EQ(snap2->global_stats.session_count, 2ULL);

        leecher2.ResetLifetimeStats();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto snap3 = leecher2.GetSnapshot();
        EXPECT_EQ(snap3->global_stats.all_time_downloaded_bytes, 0ULL);
        leecher2.Stop();
    }

    seeder.Stop();
    std::filesystem::remove_all(root);
}

TEST(PowerFeaturesIntegrationTest, PollsLocalRssFeedMatchesRuleAndIngestsTorrentWithDedup) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_rss_integ";
    const auto src_dir = root / "src";
    const auto dl_dir = root / "dl";
    const auto state_dir = root / "state";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(src_dir);
    std::filesystem::create_directories(dl_dir);
    std::filesystem::create_directories(state_dir);

    const auto payload = MakePatternBytes(32768U, 99);
    {
        std::ofstream out(src_dir / "distro_s01e01.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = src_dir / "distro_s01e01.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 16384U;
    auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes).value();

    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->SetReuseAddr(true).has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(16).has_value());
    ASSERT_TRUE(listener->SetNonBlocking(true).has_value());
    const std::uint16_t port = listener->LocalEndpoint()->port;

    const std::string xml_body =
        std::format("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                    "<rss version=\"2.0\"><channel><title>Local Distro Feed</title>"
                    "<item><title>Distro.S01E01.1080p</title><guid>ep1-1080</guid>"
                    "<enclosure url=\"http://127.0.0.1:{}/distro.torrent\" length=\"{}\" "
                    "type=\"application/x-bittorrent\"/></item>"
                    "<item><title>Distro.S01E01.720p</title><guid>ep1-720</guid>"
                    "<enclosure url=\"http://127.0.0.1:{}/distro.torrent\" length=\"{}\" "
                    "type=\"application/x-bittorrent\"/></item>"
                    "<item><title>Other.Show.S01E01.1080p</title><guid>other-1</guid>"
                    "<enclosure url=\"http://127.0.0.1:{}/other.torrent\" length=\"100\" "
                    "type=\"application/x-bittorrent\"/></item>"
                    "</channel></rss>",
                    port, torrent_bytes->size(), port, torrent_bytes->size(), port);

    std::atomic<bool> stop_server{false};
    std::thread server_thread([&]() {
        while (!stop_server.load(std::memory_order_relaxed)) {
            auto acc = listener->Accept();
            if (!acc.has_value() || !acc->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            harbour::NativeSocket client = std::move((*acc)->first);
            std::string req;
            std::byte buf[2048];
            const auto read_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (std::chrono::steady_clock::now() < read_deadline) {
                auto rd = client.Recv(buf);
                if (rd.has_value() && rd->bytes > 0) {
                    req.append(reinterpret_cast<const char*>(buf), rd->bytes);
                    if (req.find("\r\n\r\n") != std::string::npos) {
                        break;
                    }
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }
            std::string resp;
            if (req.find("GET /distro.torrent ") != std::string::npos) {
                resp = std::format("HTTP/1.1 200 OK\r\nContent-Type: application/x-bittorrent\r\n"
                                   "Content-Length: {}\r\nConnection: close\r\n\r\n",
                                   torrent_bytes->size());
                const auto hdr_bytes = std::as_bytes(std::span(resp));
                (void)client.Send(hdr_bytes);
                (void)client.Send(*torrent_bytes);
            } else {
                resp = std::format("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n"
                                   "Content-Length: {}\r\nConnection: close\r\n\r\n{}",
                                   xml_body.size(), xml_body);
                (void)client.Send(std::as_bytes(std::span(resp)));
            }
            client.Close();
        }
    });

    harbour::SessionSettings cfg;
    cfg.download_dir = dl_dir;
    cfg.state_dir = state_dir;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;

    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());

    const std::string feed_url = std::format("http://127.0.0.1:{}/feed.xml", port);
    harbour::RssRule rule;
    rule.name = "Distro HD";
    rule.enabled = true;
    rule.feed_url = feed_url;
    rule.must_contain = "Distro";
    rule.smart_episode_filter = true;
    rule.add_paused = true;
    rule.category = "Linux";
    session.UpsertRssRule(rule);
    session.AddRssFeed(feed_url, 15);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool matched_and_added = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() && !snap->rss.feeds.empty() &&
            snap->rss.feeds[0].articles.size() == 3U) {
            matched_and_added = true;
            EXPECT_EQ(snap->torrents.size(), 1U);
            EXPECT_EQ(snap->torrents[0].info_hash_hex, meta.InfoHashHex());
            EXPECT_EQ(snap->torrents[0].state, harbour::TorrentState::Paused);
            EXPECT_EQ(snap->torrents[0].category, "Linux");
            EXPECT_TRUE(snap->rss.feeds[0].articles[0].downloaded);
            EXPECT_FALSE(snap->rss.feeds[0].articles[1].downloaded);
            EXPECT_FALSE(snap->rss.feeds[0].articles[2].downloaded);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(matched_and_added);

    // Refreshing again must not duplicate the torrent or re-download S01E01
    session.RefreshAllRssFeeds();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(session.GetSnapshot()->torrents.size(), 1U);

    session.Stop();
    stop_server.store(true, std::memory_order_relaxed);
    server_thread.join();
    listener->Close();

    EXPECT_TRUE(std::filesystem::exists(state_dir / "rss.dat"));
    std::filesystem::remove_all(root);
}

TEST(PowerFeaturesIntegrationTest, VpnBindKillSwitchEngagesAndRecovers) {
    std::atomic<int> phase{0};

    harbour::SessionSettings cfg;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.bind_interface = "TestVPN";

    harbour::Session session(cfg);
    session.SetInterfaceEnumerator([&phase]() -> std::vector<harbour::NetworkInterfaceInfo> {
        const int p = phase.load(std::memory_order_relaxed);
        if (p == 0 || p == 2) {
            return {harbour::NetworkInterfaceInfo{
                "TestVPN", "Test VPN Adapter", true, false, harbour::IpAddress::LoopbackV4(),
                std::nullopt}};
        }
        if (p == 3) {
            return {harbour::NetworkInterfaceInfo{
                "TestVPN", "Test VPN Adapter", true, false, std::nullopt,
                harbour::IpAddress::LoopbackV6()}};
        }
        return {};
    });

    ASSERT_TRUE(session.Start().has_value());
    EXPECT_NE(session.ListenPort(), 0U);
    {
        const auto snap = session.GetSnapshot();
        EXPECT_FALSE(snap->kill_switch_active);
        EXPECT_EQ(snap->bound_interface, "TestVPN");
    }

    // Drop interface -> kill-switch engages within ~2s reactor poll
    phase.store(1, std::memory_order_relaxed);
    bool kill_engaged = false;
    for (int i = 0; i < 40; ++i) {
        const auto snap = session.GetSnapshot();
        if (snap->kill_switch_active && snap->listen_port == 0U) {
            kill_engaged = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_TRUE(kill_engaged);
    EXPECT_EQ(session.ListenPort(), 0U);

    // Recover interface -> kill-switch disengages and listener rebinds
    phase.store(2, std::memory_order_relaxed);
    bool recovered = false;
    for (int i = 0; i < 40; ++i) {
        const auto snap = session.GetSnapshot();
        if (!snap->kill_switch_active && snap->listen_port != 0U) {
            recovered = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_TRUE(recovered);
    EXPECT_NE(session.ListenPort(), 0U);

    // Switch to IPv6-only interface -> kill-switch remains inactive
    phase.store(3, std::memory_order_relaxed);
    std::this_thread::sleep_for(std::chrono::milliseconds(2300));
    EXPECT_FALSE(session.GetSnapshot()->kill_switch_active);

    session.Stop();
}

TEST(PowerFeaturesIntegrationTest, ResetLifetimeStatsClearsPersistedStats) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_reset_stats_integ";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    {
        harbour::LifetimeStats seed;
        seed.all_time_downloaded_bytes = 50000ULL;
        seed.all_time_uploaded_bytes = 25000ULL;
        seed.all_time_hashfail_count = 3ULL;
        seed.session_count = 9ULL;
        const auto encoded = harbour::EncodeLifetimeStats(seed);
        std::ofstream out(root / "stats.dat", std::ios::binary);
        out.write(reinterpret_cast<const char*>(encoded.data()),
                  static_cast<std::streamsize>(encoded.size()));
    }

    harbour::SessionSettings cfg;
    cfg.state_dir = root;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;

    {
        harbour::Session s1(cfg);
        ASSERT_TRUE(s1.Start().has_value());
        EXPECT_EQ(s1.GetSnapshot()->global_stats.session_count, 10ULL);
        EXPECT_EQ(s1.GetSnapshot()->global_stats.all_time_downloaded_bytes, 50000ULL);
        s1.ResetLifetimeStats();
        bool reset_seen = false;
        for (int i = 0; i < 20; ++i) {
            const auto gs = s1.GetSnapshot()->global_stats;
            if (gs.session_count == 1ULL && gs.all_time_downloaded_bytes == 0ULL &&
                gs.all_time_uploaded_bytes == 0ULL && gs.all_time_hashfail_count == 0ULL) {
                reset_seen = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        EXPECT_TRUE(reset_seen);
        s1.Stop();
    }

    {
        harbour::Session s2(cfg);
        ASSERT_TRUE(s2.Start().has_value());
        const auto gs = s2.GetSnapshot()->global_stats;
        EXPECT_EQ(gs.session_count, 2ULL);
        EXPECT_EQ(gs.all_time_downloaded_bytes, 0ULL);
        s2.Stop();
    }

    std::filesystem::remove_all(root);
}
