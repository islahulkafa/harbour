#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "bencode/bencode.hpp"
#include "session/session_log.hpp"
#include "storage/disk_manager.hpp"
#include "storage/piece_mapper.hpp"
#include "swarm/piece_picker.hpp"
#include "swarm/super_seeder.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

harbour::TorrentMeta MakeSingleFileMeta(std::uint32_t piece_count, std::uint32_t piece_len) {
    const std::uint64_t total = static_cast<std::uint64_t>(piece_count) * piece_len;
    std::string hashes(piece_count * 20U, 'a');
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("video.mkv")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(total)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_len)});
    info.emplace("pieces", harbour::BencodeValue{std::move(hashes)});
    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::ParseTorrentBytes(
               harbour::EncodeBencode(harbour::BencodeValue{std::move(root)}))
        .value();
}

harbour::DiskRenameFileResult WaitRenameCompletion(harbour::DiskManager& disk) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        auto completions = disk.PopCompletions();
        for (auto& c : completions) {
            if (auto* r = std::get_if<harbour::DiskRenameFileResult>(&c)) {
                return *r;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return harbour::DiskRenameFileResult{
        0,
        0,
        {},
        harbour::MakeError(harbour::ErrorCode::Timeout, "Timed out waiting for rename").error()};
}

} // namespace

TEST(PiecePickerTest, FirstAndLastPiecePriorityPicksBoundaryPiecesFirst) {
    const auto meta = MakeSingleFileMeta(6, 16384);
    std::vector<bool> have(6, false);
    std::vector<harbour::FilePriority> prios{harbour::FilePriority::Normal};

    harbour::PiecePicker picker(meta, have, prios);
    picker.SetFirstLastPiecePriority(true);

    // Peer has all pieces; without edge priority availability is uniform [1,1,1,1,1,1].
    const std::vector<bool> peer_bf(6, true);
    picker.AddPeerBitfield(peer_bf);

    const auto pick1 = picker.PickNextBlocks(1, peer_bf, 1);
    ASSERT_EQ(pick1.size(), 1U);
    EXPECT_TRUE(pick1[0].piece == 0U || pick1[0].piece == 5U);
    const std::uint32_t first_picked = pick1[0].piece;

    const auto pick2 = picker.PickNextBlocks(2, peer_bf, 1);
    ASSERT_EQ(pick2.size(), 1U);
    EXPECT_EQ(pick2[0].piece, first_picked == 0U ? 5U : 0U);
}

TEST(SuperSeederTest, OffersOneRarePiecePerPeerAndUnlocksOnRedistribution) {
    harbour::SuperSeeder ss(4);
    const std::vector<bool> empty_bf(4, false);
    const auto t0 = std::chrono::steady_clock::now();

    ss.OnPeerConnected(10);
    ss.OnPeerConnected(20);

    const auto offer1 = ss.PickOfferForPeer(10, empty_bf, t0);
    ASSERT_TRUE(offer1.has_value());
    EXPECT_TRUE(ss.IsPieceAllowedForPeer(10, *offer1));
    EXPECT_FALSE(ss.IsPieceAllowedForPeer(10, (*offer1 + 1U) % 4U));

    // Peer 20 should get a different piece because offer1 is already in flight.
    const auto offer2 = ss.PickOfferForPeer(20, empty_bf, t0);
    ASSERT_TRUE(offer2.has_value());
    EXPECT_NE(*offer2, *offer1);

    // While offer1 is not yet redistributed, peer 10 cannot get a second offer.
    EXPECT_FALSE(ss.PickOfferForPeer(10, empty_bf, t0).has_value());

    // Peer 20 reports HAVE for offer1 (redistributed in swarm) -> peer 10 unlocks!
    ss.OnPeerHave(20, *offer1);
    std::vector<bool> peer10_bf(4, false);
    peer10_bf[*offer1] = true;
    const auto offer1_next = ss.PickOfferForPeer(10, peer10_bf, t0);
    ASSERT_TRUE(offer1_next.has_value());
    EXPECT_NE(*offer1_next, *offer1);
    EXPECT_NE(*offer1_next, *offer2);
}

TEST(SuperSeederTest, ExpiresStalledOfferAfterTimeout) {
    harbour::SuperSeeder ss(3);
    const std::vector<bool> empty_bf(3, false);
    ss.OnPeerConnected(1);

    const auto t0 = std::chrono::steady_clock::now();
    const auto offer = ss.PickOfferForPeer(1, empty_bf, t0, std::chrono::seconds(60));
    ASSERT_TRUE(offer.has_value());
    EXPECT_FALSE(
        ss.PickOfferForPeer(1, empty_bf, t0 + std::chrono::seconds(10), std::chrono::seconds(60))
            .has_value());

    // After 61s stalled offer expires and peer can receive an offer again.
    const auto reoffer =
        ss.PickOfferForPeer(1, empty_bf, t0 + std::chrono::seconds(61), std::chrono::seconds(60));
    ASSERT_TRUE(reoffer.has_value());
}

TEST(TorrentExportTest, ExportsV1AndHybridTorrentsPreservingExactInfoHashes) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_export_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const auto payload_path = root / "sample.bin";
    {
        std::ofstream out(payload_path, std::ios::binary);
        std::string data(40000U, 'Z');
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    harbour::TorrentCreateOptions opts;
    opts.source_path = payload_path;
    opts.version = harbour::TorrentVersion::Hybrid;
    opts.piece_length = 16384U;
    opts.tracker_tiers = {{"http://tracker.one/announce"}, {"http://tracker.two/announce"}};
    opts.web_seeds = {"http://cdn.example.com/sample.bin"};
    opts.comment = "milestone 19 test";

    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value()) << torrent_bytes.error().message;

    auto parsed = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;

    auto exported = harbour::ExportTorrentBytes(*parsed);
    ASSERT_TRUE(exported.has_value()) << exported.error().message;

    auto reparsed = harbour::ParseTorrentBytes(*exported);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;

    EXPECT_EQ(reparsed->info_hash_v1, parsed->info_hash_v1);
    EXPECT_EQ(reparsed->info_hash_v2, parsed->info_hash_v2);
    EXPECT_EQ(reparsed->raw_info_bytes, parsed->raw_info_bytes);
    EXPECT_EQ(reparsed->tracker_tiers.size(), 2U);
    EXPECT_EQ(reparsed->web_seeds, parsed->web_seeds);
    EXPECT_EQ(reparsed->piece_layers.size(), parsed->piece_layers.size());

    std::filesystem::remove_all(root);
}

TEST(ResumeDataTest, RoundTripsSuperSeedingFirstLastAndFileRenames) {
    harbour::ResumeData in;
    in.info_hash.fill(std::byte{0x42});
    in.name = "Renamed Release";
    in.save_path = "C:/Downloads";
    in.have_pieces = {true, false, true};
    in.first_last_piece_priority = true;
    in.super_seeding = true;
    in.file_path_overrides[0] = "renamed/part1.mkv";
    in.file_path_overrides[2] = "sub/extra.srt";

    const auto encoded = harbour::EncodeResumeData(in);
    const auto decoded = harbour::DecodeResumeData(encoded);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(decoded->name, "Renamed Release");
    EXPECT_TRUE(decoded->first_last_piece_priority);
    EXPECT_TRUE(decoded->super_seeding);
    ASSERT_EQ(decoded->file_path_overrides.size(), 2U);
    EXPECT_EQ(decoded->file_path_overrides.at(0), "renamed/part1.mkv");
    EXPECT_EQ(decoded->file_path_overrides.at(2), "sub/extra.srt");
}

TEST(DiskRenameTest, RenamesFileOnDiskAndRejectsTraversal) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_disk_rename_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    EXPECT_FALSE(harbour::ValidateSafeRelativePath("").has_value());
    EXPECT_FALSE(harbour::ValidateSafeRelativePath("../escape.bin").has_value());
    EXPECT_FALSE(harbour::ValidateSafeRelativePath("C:/abs/file.bin").has_value());
    EXPECT_EQ(harbour::ValidateSafeRelativePath("dir\\sub/file.bin").value(), "dir/sub/file.bin");

    const auto payload_path = root / "orig.bin";
    {
        std::ofstream out(payload_path, std::ios::binary);
        std::string data(16384U, 'Q');
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    harbour::TorrentCreateOptions opts;
    opts.source_path = payload_path;
    opts.version = harbour::TorrentVersion::V1;
    opts.piece_length = 16384U;
    auto torrent_bytes = harbour::CreateTorrentBytes(opts);
    ASSERT_TRUE(torrent_bytes.has_value());
    auto meta = harbour::ParseTorrentBytes(*torrent_bytes).value();

    harbour::DiskManager disk(1, 1024U * 1024U, []() {});
    ASSERT_TRUE(disk.RegisterTorrent(1, meta, root, {harbour::FilePriority::Normal}).has_value());

    // Reject path traversal
    disk.AsyncRenameFile(1, 0, "../evil.bin");
    const auto bad = WaitRenameCompletion(disk);
    EXPECT_TRUE(bad.error.has_value());

    // Valid rename moves orig.bin -> nested/moved.bin
    disk.AsyncRenameFile(1, 0, "nested/moved.bin");
    const auto good = WaitRenameCompletion(disk);
    ASSERT_FALSE(good.error.has_value()) << good.error->message;
    EXPECT_EQ(good.new_relative_path.generic_string(), "nested/moved.bin");
    EXPECT_FALSE(std::filesystem::exists(payload_path));
    EXPECT_TRUE(std::filesystem::exists(root / "nested" / "moved.bin"));

    disk.UnregisterTorrent(1);
    std::filesystem::remove_all(root);
}

TEST(SessionLogTest, RingBufferEvictsOldestAndTracksGeneration) {
    harbour::SessionLog log(4);
    const std::uint64_t initial_gen = log.Generation();

    for (int i = 1; i <= 6; ++i) {
        log.Append(harbour::LogLevel::Info, harbour::LogCategory::Session,
                   "msg-" + std::to_string(i));
    }

    EXPECT_EQ(log.Generation(), initial_gen + 6U);
    const auto entries = log.Entries();
    ASSERT_EQ(entries.size(), 4U);
    EXPECT_EQ(entries[0].seq, 3U);
    EXPECT_EQ(entries[0].message, "msg-3");
    EXPECT_EQ(entries[3].seq, 6U);
    EXPECT_EQ(entries[3].message, "msg-6");

    log.Clear();
    EXPECT_TRUE(log.Entries().empty());
    EXPECT_EQ(log.Generation(), initial_gen + 7U);

    log.Append(harbour::LogLevel::Warning, harbour::LogCategory::Tracker, "after-clear");
    const auto after = log.Entries();
    ASSERT_EQ(after.size(), 1U);
    EXPECT_EQ(after[0].seq, 7U);
    EXPECT_EQ(after[0].level, harbour::LogLevel::Warning);
    EXPECT_EQ(after[0].category, harbour::LogCategory::Tracker);
}
