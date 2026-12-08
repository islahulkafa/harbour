#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "crypto/merkle_tree.hpp"
#include "peer/peer_codec.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::vector<std::byte> MakeBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((i * 37U + seed) & 0xFFU);
    }
    return out;
}

} // namespace

TEST(MerkleTreeTest, ZeroHashTowerAndProofVerification) {
    const auto& z0 = harbour::MerkleZeroHash(0U);
    for (std::byte b : z0) {
        EXPECT_EQ(b, std::byte{0});
    }
    EXPECT_EQ(harbour::MerkleZeroHash(1U), harbour::HashPair(z0, z0));

    const auto small = MakeBytes(12000U, 5U);
    EXPECT_EQ(harbour::ComputePieceRoot(small, 16384U, false), harbour::Sha256Digest(small));

    std::vector<harbour::Sha256Hash> pieces(4);
    for (std::size_t i = 0; i < 4; ++i) {
        const auto pdata = MakeBytes(32768U, static_cast<std::uint8_t>(i + 1));
        pieces[i] = harbour::ComputePieceRoot(pdata, 32768U, true);
    }
    const auto file_root = harbour::ComputeFileRootFromPieceLayer(pieces, 32768U);
    const std::uint32_t pl_h = harbour::PieceLayerHeight(32768U);
    const auto uncles = harbour::BuildUncleProof(pieces, pl_h, 0U, 2U, 1U);
    ASSERT_EQ(uncles.size(), 1U);
    EXPECT_TRUE(harbour::VerifyMerkleProof(
        file_root, pl_h, 0U, std::span<const harbour::Sha256Hash>(pieces.data(), 2U), uncles
    ));

    auto tampered = pieces;
    tampered[0][0] ^= std::byte{0x01};
    EXPECT_FALSE(harbour::VerifyMerkleProof(
        file_root, pl_h, 0U, std::span<const harbour::Sha256Hash>(tampered.data(), 2U), uncles
    ));
}

TEST(TorrentV2Test, CreatesAndParsesHybridAndPureV2WithoutPadFilesOnDisk) {
    const auto root_dir = std::filesystem::temp_directory_path() / "harbour_v2_unit";
    const auto src_dir = root_dir / "payload";
    const auto dl_dir = root_dir / "dl";
    std::filesystem::remove_all(root_dir);
    std::filesystem::create_directories(src_dir / "sub");
    std::filesystem::create_directories(dl_dir);

    const auto a_bytes = MakeBytes(20000U, 11U);
    const auto b_bytes = MakeBytes(40000U, 29U);
    {
        std::ofstream fa(src_dir / "a.bin", std::ios::binary);
        fa.write(reinterpret_cast<const char*>(a_bytes.data()), static_cast<std::streamsize>(a_bytes.size()));
        std::ofstream fb(src_dir / "sub" / "b.bin", std::ios::binary);
        fb.write(reinterpret_cast<const char*>(b_bytes.data()), static_cast<std::streamsize>(b_bytes.size()));
    }

    harbour::TorrentCreateOptions hybrid_opts;
    hybrid_opts.source_path = src_dir;
    hybrid_opts.piece_length = 16384U;
    hybrid_opts.version = harbour::TorrentVersion::Hybrid;
    auto hybrid_raw = harbour::CreateTorrentBytes(hybrid_opts);
    ASSERT_TRUE(hybrid_raw.has_value()) << hybrid_raw.error().ToString();

    auto hybrid_meta = harbour::ParseTorrentBytes(*hybrid_raw);
    ASSERT_TRUE(hybrid_meta.has_value()) << hybrid_meta.error().ToString();
    EXPECT_EQ(hybrid_meta->version, harbour::TorrentVersion::Hybrid);
    EXPECT_TRUE(hybrid_meta->HasV1());
    EXPECT_TRUE(hybrid_meta->HasV2());
    EXPECT_TRUE(hybrid_meta->HasAllPieceLayers());
    EXPECT_EQ(hybrid_meta->PayloadTotalBytes(), 60000ULL);
    EXPECT_TRUE(hybrid_meta->SecondarySwarmHash().has_value());

    bool saw_pad = false;
    for (const auto& f : hybrid_meta->files) {
        if (f.is_pad) saw_pad = true;
    }
    EXPECT_TRUE(saw_pad);

    harbour::DiskManager disk(1U, 1024ULL * 1024ULL, [] {});
    ASSERT_TRUE(disk.RegisterTorrent(1U, *hybrid_meta, src_dir.parent_path(), {}, false).has_value());
    disk.AsyncCheckExistingData(1U);
    std::vector<harbour::DiskCompletion> comps;
    for (int i = 0; i < 100 && comps.empty(); ++i) {
        comps = disk.PopCompletions();
        if (comps.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    ASSERT_FALSE(comps.empty());
    const auto* cr = std::get_if<harbour::DiskCheckResult>(&comps.front());
    ASSERT_NE(cr, nullptr);
    ASSERT_TRUE(cr->have_pieces.has_value());
    for (bool have : *cr->have_pieces) {
        EXPECT_TRUE(have);
    }
    EXPECT_FALSE(std::filesystem::exists(src_dir / ".pad"));

    harbour::TorrentCreateOptions v2_opts = hybrid_opts;
    v2_opts.version = harbour::TorrentVersion::V2;
    auto v2_raw = harbour::CreateTorrentBytes(v2_opts);
    ASSERT_TRUE(v2_raw.has_value());
    auto v2_meta = harbour::ParseTorrentBytes(*v2_raw);
    ASSERT_TRUE(v2_meta.has_value()) << v2_meta.error().ToString();
    EXPECT_EQ(v2_meta->version, harbour::TorrentVersion::V2);
    EXPECT_FALSE(v2_meta->HasV1());
    EXPECT_TRUE(v2_meta->HasV2());
    EXPECT_EQ(v2_meta->PieceSize(0U), 16384U);
    EXPECT_EQ(v2_meta->PieceSize(1U), 3616U);
    EXPECT_EQ(v2_meta->PieceSize(2U), 16384U);
    EXPECT_EQ(v2_meta->PieceSize(4U), 7232U);

    disk.UnregisterTorrent(1U);
    std::filesystem::remove_all(root_dir);
}

TEST(MagnetV2Test, ParsesAndFormatsBtmhAndHybridMagnets) {
    harbour::InfoHash v1{};
    harbour::Sha256Hash v2{};
    v1[0] = std::byte{0xAB};
    v2[0] = std::byte{0xCD};
    v2[31] = std::byte{0xEF};

    const std::string hybrid_uri = harbour::FormatMagnetUri(v1, v2, "Ubuntu");
    auto parsed_hybrid = harbour::ParseMagnetUri(hybrid_uri);
    ASSERT_TRUE(parsed_hybrid.has_value()) << parsed_hybrid.error().ToString();
    ASSERT_TRUE(parsed_hybrid->info_hash_v1.has_value());
    ASSERT_TRUE(parsed_hybrid->info_hash_v2.has_value());
    EXPECT_EQ(*parsed_hybrid->info_hash_v1, v1);
    EXPECT_EQ(*parsed_hybrid->info_hash_v2, v2);
    EXPECT_EQ(parsed_hybrid->info_hash, v1);

    const std::string v2_uri = harbour::FormatMagnetUri(std::nullopt, v2, "PureV2");
    auto parsed_v2 = harbour::ParseMagnetUri(v2_uri);
    ASSERT_TRUE(parsed_v2.has_value()) << parsed_v2.error().ToString();
    EXPECT_FALSE(parsed_v2->info_hash_v1.has_value());
    ASSERT_TRUE(parsed_v2->info_hash_v2.has_value());
    EXPECT_EQ(parsed_v2->info_hash, harbour::TruncateV2InfoHash(v2));
}

TEST(PeerWireV2Test, RoundTripsHandshakeBitAndHashMessages) {
    harbour::PeerHandshake hs{};
    hs.SetSupportsV2(true);
    const auto raw_hs = harbour::EncodeHandshake(hs);
    harbour::PeerHandshake dec_hs{};
    auto ok_hs = harbour::TryDecodeHandshake(raw_hs, dec_hs);
    ASSERT_TRUE(ok_hs.has_value() && *ok_hs);
    EXPECT_TRUE(dec_hs.SupportsV2());

    harbour::Sha256Hash root{};
    root[0] = std::byte{0x42};
    const auto req_bytes = harbour::EncodeWireMessage(harbour::WireHashRequest{root, 2U, 0U, 4U, 1U});
    std::size_t consumed = 0;
    auto req_dec = harbour::TryDecodeWireMessage(req_bytes, consumed);
    ASSERT_TRUE(req_dec.has_value() && req_dec->has_value());
    EXPECT_EQ(consumed, req_bytes.size());
    EXPECT_TRUE(std::holds_alternative<harbour::WireHashRequest>(**req_dec));

    std::vector<harbour::Sha256Hash> hashes(2);
    hashes[1][0] = std::byte{0x99};
    const auto res_bytes = harbour::EncodeWireMessage(harbour::WireHashes{root, 0U, 0U, 2U, 0U, hashes});
    auto res_dec = harbour::TryDecodeWireMessage(res_bytes, consumed);
    ASSERT_TRUE(res_dec.has_value() && res_dec->has_value());
    const auto* hs_msg = std::get_if<harbour::WireHashes>(&**res_dec);
    ASSERT_NE(hs_msg, nullptr);
    EXPECT_EQ(hs_msg->hashes, hashes);

    const auto rej_bytes = harbour::EncodeWireMessage(harbour::WireHashReject{root, 2U, 0U, 4U, 1U});
    auto rej_dec = harbour::TryDecodeWireMessage(rej_bytes, consumed);
    ASSERT_TRUE(rej_dec.has_value() && rej_dec->has_value());
    EXPECT_TRUE(std::holds_alternative<harbour::WireHashReject>(**rej_dec));
}

TEST(ResumeV2Test, RoundTripsInfoHashV2AndPieceLayers) {
    harbour::ResumeData in;
    in.info_hash[0] = std::byte{0x01};
    harbour::Sha256Hash v2{};
    v2[0] = std::byte{0x22};
    in.info_hash_v2 = v2;
    harbour::Sha256Hash root{};
    root[0] = std::byte{0x33};
    in.piece_layers.emplace(root, std::vector<harbour::Sha256Hash>{v2, root});

    const auto enc = harbour::EncodeResumeData(in);
    auto dec = harbour::DecodeResumeData(enc);
    ASSERT_TRUE(dec.has_value()) << dec.error().ToString();
    ASSERT_TRUE(dec->info_hash_v2.has_value());
    EXPECT_EQ(*dec->info_hash_v2, v2);
    ASSERT_TRUE(dec->piece_layers.contains(root));
    EXPECT_EQ(dec->piece_layers.at(root).size(), 2U);
}
