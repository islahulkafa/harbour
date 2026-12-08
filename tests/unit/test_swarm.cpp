#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "swarm/choker.hpp"
#include "swarm/piece_picker.hpp"
#include "swarm/rate_limiter.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

harbour::TorrentMeta MakeTestMeta(std::uint32_t piece_count, std::uint32_t piece_len) {
    const std::uint64_t total = static_cast<std::uint64_t>(piece_count) * piece_len;
    std::string hashes(piece_count * 20U, 'x');
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("test.bin")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(total)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_len)});
    info.emplace("pieces", harbour::BencodeValue{std::move(hashes)});
    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::ParseTorrentBytes(
               harbour::EncodeBencode(harbour::BencodeValue{std::move(root)}))
        .value();
}

} // namespace

TEST(PiecePickerTest, PicksRarestFirstThenEntersEndgameAndCancelsDuplicates) {
    const auto meta = MakeTestMeta(3, 16384);
    std::vector<bool> have(3, false);
    std::vector<harbour::FilePriority> prios{harbour::FilePriority::Normal};

    harbour::PiecePicker picker(meta, have, prios);

    // Peer 1 has [0, 1, 2], Peer 2 has [0, 1], Peer 3 has [0] => avail = [3, 2, 1]
    const std::vector<bool> p1{true, true, true};
    const std::vector<bool> p2{true, true, false};
    const std::vector<bool> p3{true, false, false};
    picker.AddPeerBitfield(p1);
    picker.AddPeerBitfield(p2);
    picker.AddPeerBitfield(p3);

    const auto pick1 = picker.PickNextBlocks(101, p1, 1);
    ASSERT_EQ(pick1.size(), 1U);
    EXPECT_EQ(pick1[0].piece, 2U); // rarest (avail 1)

    const auto pick2 = picker.PickNextBlocks(102, p2, 1);
    ASSERT_EQ(pick2.size(), 1U);
    EXPECT_EQ(pick2[0].piece, 1U); // next rarest (avail 2)

    const auto pick3 = picker.PickNextBlocks(103, p3, 1);
    ASSERT_EQ(pick3.size(), 1U);
    EXPECT_EQ(pick3[0].piece, 0U); // last remaining block -> triggers endgame!
    EXPECT_TRUE(picker.IsEndgame());

    // In endgame, peer 104 (with only piece 0) can duplicate-request in-flight block 0
    const auto dup = picker.PickNextBlocks(104, p3, 1);
    ASSERT_EQ(dup.size(), 1U);
    EXPECT_EQ(dup[0].piece, 0U);

    EXPECT_TRUE(picker.MarkBlockReceived(0, 0));
    const auto cancels = picker.TakeEndgameCancellations(0, 0, 103);
    ASSERT_EQ(cancels.size(), 1U);
    EXPECT_EQ(cancels[0].first, 104U);
    EXPECT_EQ(cancels[0].second.piece, 0U);

    picker.MarkPieceVerified(0);
    EXPECT_TRUE(picker.MarkBlockReceived(1, 0));
    picker.MarkPieceVerified(1);
    EXPECT_TRUE(picker.MarkBlockReceived(2, 0));
    picker.MarkPieceVerified(2);
    EXPECT_TRUE(picker.IsComplete());
}

TEST(ChokerTest, UnchokesTopUploadersAndRotatesOptimisticPeer) {
    harbour::Choker choker;
    std::vector<harbour::ChokerPeerSnapshot> peers{
        {.id = 1,
         .peer_interested = true,
         .currently_choked = true,
         .snubbed = false,
         .download_bps = 500.0,
         .upload_bps = 0.0},
        {.id = 2,
         .peer_interested = true,
         .currently_choked = true,
         .snubbed = false,
         .download_bps = 1000.0,
         .upload_bps = 0.0},
        {.id = 3,
         .peer_interested = true,
         .currently_choked = true,
         .snubbed = true,
         .download_bps = 9000.0,
         .upload_bps = 0.0}, // snubbed!
        {.id = 4,
         .peer_interested = true,
         .currently_choked = true,
         .snubbed = false,
         .download_bps = 100.0,
         .upload_bps = 0.0},
    };

    const auto d1 = choker.Evaluate(peers, false, 2);
    // Top 1 regular (peer 2) + 1 optimistic (not snubbed peer 3!)
    ASSERT_EQ(d1.to_unchoke.size(), 2U);
    EXPECT_EQ(d1.to_unchoke[0], 2U);
    EXPECT_NE(d1.to_unchoke[1], 3U);
}

TEST(RateLimiterTest, EnforcesTokenBucketBudgetAndUnlimitedZero) {
    harbour::RateLimiter unlimited(0);
    EXPECT_EQ(unlimited.TryConsume(100000), 100000U);

    harbour::RateLimiter limited(1000);
    const auto t0 = std::chrono::steady_clock::now();
    limited.Reset(t0);
    EXPECT_EQ(limited.TryConsume(1500), 1000U);
    EXPECT_EQ(limited.TryConsume(500), 0U);

    limited.Refill(t0 + std::chrono::milliseconds(500));
    EXPECT_EQ(limited.TryConsume(600), 500U);
}

TEST(PiecePickerTest, CancelSingleBlockReleasesOnlyTimedOutBlock) {
    harbour::TorrentMeta meta{};
    meta.name = "two_piece";
    meta.piece_length = 32768;
    meta.total_length = 65536;
    meta.files.push_back({"two_piece.bin", 65536, 0, false, std::nullopt});
    meta.piece_hashes.resize(2);

    harbour::PiecePicker picker(
        meta, std::vector<bool>(2, false),
        std::vector<harbour::FilePriority>(1, harbour::FilePriority::Normal));
    const std::vector<bool> peer_have{true, false};
    picker.AddPeerBitfield(peer_have);

    const auto picked1 = picker.PickNextBlocks(1, peer_have, 2);
    ASSERT_EQ(picked1.size(), 2U);

    // Cancel only block 0; block 1 stays owned by peer 1, while peer 2 can pick block 0.
    picker.CancelBlockRequest(picked1[0], 1);
    const auto picked2 = picker.PickNextBlocks(2, peer_have, 2);
    ASSERT_EQ(picked2.size(), 1U);
    EXPECT_EQ(picked2[0].offset, picked1[0].offset);
}
