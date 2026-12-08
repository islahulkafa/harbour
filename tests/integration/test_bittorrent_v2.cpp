#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>
#include <vector>

#include "crypto/merkle_tree.hpp"
#include "session/session.hpp"
#include "swarm/piece_picker.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::vector<std::byte> MakeData(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((i * 53U + seed) & 0xFFU);
    }
    return out;
}

std::vector<std::byte> ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

void WriteFile(const std::filesystem::path& path, std::span<const std::byte> data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

} // namespace

TEST(BitTorrentV2IntegrationTest, TransfersPureV2TorrentViaBtmhMagnetAndPieceLayers) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_bep52_pure_v2";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir / "v2bundle");
    std::filesystem::create_directories(leech_dir);

    const auto file_a = MakeData(40000U, 3U);
    const auto file_b = MakeData(36000U, 19U);
    WriteFile(seed_dir / "v2bundle" / "a.bin", file_a);
    WriteFile(seed_dir / "v2bundle" / "b.bin", file_b);

    harbour::TorrentCreateOptions opts;
    opts.source_path = seed_dir / "v2bundle";
    opts.piece_length = 16384U;
    opts.version = harbour::TorrentVersion::V2;
    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(meta.has_value());

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;
    seed_cfg.encryption = harbour::EncryptionPolicy::Prefer;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent_bytes, seed_dir).has_value());

    bool seeder_ready = false;
    for (int i = 0; i < 60; ++i) {
        const auto snap = seeder.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents.front().state == harbour::TorrentState::Seeding) {
            seeder_ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(seeder_ready);

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());

    const std::string btmh = harbour::FormatMagnetUri(std::nullopt, meta->info_hash_v2, meta->name) +
        std::format("&x.pe=127.0.0.1:{}", seeder.ListenPort());
    ASSERT_TRUE(leecher.AddMagnet(btmh, leech_dir).has_value());

    bool leech_done = false;
    for (int i = 0; i < 160; ++i) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents.front().state == harbour::TorrentState::Seeding) {
            leech_done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(leech_done);
    EXPECT_EQ(ReadAll(leech_dir / "v2bundle" / "a.bin"), file_a);
    EXPECT_EQ(ReadAll(leech_dir / "v2bundle" / "b.bin"), file_b);

    leecher.Stop();
    seeder.Stop();
    std::filesystem::remove_all(root);
}

TEST(BitTorrentV2IntegrationTest, TransfersHybridTorrentWithoutMaterializingPadFiles) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_bep52_hybrid";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir / "hyb");
    std::filesystem::create_directories(leech_dir);

    const auto file_a = MakeData(20000U, 7U);
    const auto file_b = MakeData(25000U, 13U);
    WriteFile(seed_dir / "hyb" / "a.bin", file_a);
    WriteFile(seed_dir / "hyb" / "b.bin", file_b);

    harbour::TorrentCreateOptions opts;
    opts.source_path = seed_dir / "hyb";
    opts.piece_length = 16384U;
    opts.version = harbour::TorrentVersion::Hybrid;
    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(meta.has_value());
    ASSERT_TRUE(meta->SecondarySwarmHash().has_value());

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent_bytes, seed_dir).has_value());

    bool seeder_ready = false;
    for (int i = 0; i < 60; ++i) {
        const auto snap = seeder.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents.front().state == harbour::TorrentState::Seeding) {
            seeder_ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_TRUE(seeder_ready);

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());

    const std::string btmh_only =
        harbour::FormatMagnetUri(std::nullopt, meta->info_hash_v2, meta->name) +
        std::format("&x.pe=127.0.0.1:{}", seeder.ListenPort());
    ASSERT_TRUE(leecher.AddMagnet(btmh_only, leech_dir).has_value());

    bool leech_done = false;
    for (int i = 0; i < 160; ++i) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents.front().state == harbour::TorrentState::Seeding) {
            leech_done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(leech_done);
    EXPECT_EQ(ReadAll(leech_dir / "hyb" / "a.bin"), file_a);
    EXPECT_EQ(ReadAll(leech_dir / "hyb" / "b.bin"), file_b);
    EXPECT_FALSE(std::filesystem::exists(leech_dir / "hyb" / ".pad"));

    leecher.Stop();
    seeder.Stop();
    std::filesystem::remove_all(root);
}

TEST(BitTorrentV2IntegrationTest, PiecePickerBlockRecoveryPreservesValidBlocks) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_bep52_block_rec";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto good = MakeData(49152U, 41U);
    WriteFile(root / "rec.bin", good);
    harbour::TorrentCreateOptions opts;
    opts.source_path = root / "rec.bin";
    opts.piece_length = 65536U;
    opts.version = harbour::TorrentVersion::V2;
    auto tbytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(tbytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*tbytes);
    ASSERT_TRUE(meta.has_value());

    harbour::PiecePicker picker(*meta, std::vector<bool>{false}, {harbour::FilePriority::Normal});
    EXPECT_FALSE(picker.MarkBlockReceived(0U, 0U));
    EXPECT_FALSE(picker.MarkBlockReceived(0U, 16384U));
    EXPECT_TRUE(picker.MarkBlockReceived(0U, 32768U));

    auto local_blocks = harbour::ComputeBlockHashes(good);
    auto remote_blocks = local_blocks;
    local_blocks[1][0] ^= std::byte{0xFF};
    EXPECT_TRUE(harbour::VerifyMerkleProof(
        *meta->files[0].pieces_root, 0U, 0U, remote_blocks, {}
    ));

    const std::array<std::uint32_t, 1> failed{16384U};
    picker.MarkBlocksFailed(0U, failed);
    const std::vector<bool> peer_has{true};
    const auto next = picker.PickNextBlocks(1U, peer_has, 4U);
    ASSERT_EQ(next.size(), 1U);
    EXPECT_EQ(next[0].offset, 16384U);

    std::filesystem::remove_all(root);
}
