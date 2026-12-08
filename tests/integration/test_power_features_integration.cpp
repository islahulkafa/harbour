#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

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

} // namespace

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
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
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

    // Connect both leechers to the super-seeder AND to each other so HAVE redistributions unlock offers.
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
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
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

    const std::string magnet_uri = std::format(
        "magnet:?xt=urn:btih:{}&dn=Initial+Magnet+Name&x.pe=127.0.0.1:{}",
        meta.InfoHashHex(),
        seeder.ListenPort()
    );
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
        if (!snap->torrents.empty() &&
            snap->torrents[0].name == "Custom Title" &&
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
