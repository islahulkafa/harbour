#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "platform/poller.hpp"
#include "storage/block_cache.hpp"
#include "storage/disk_manager.hpp"
#include "storage/piece_mapper.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::vector<std::byte> MakePattern(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 31U) & 0xFFU);
    }
    return out;
}

harbour::TorrentMeta BuildMultiFileMeta(
    const std::vector<std::byte>& payload0,
    const std::vector<std::byte>& payload1,
    std::uint32_t piece_length
) {
    std::vector<std::byte> combined;
    combined.insert(combined.end(), payload0.begin(), payload0.end());
    combined.insert(combined.end(), payload1.begin(), payload1.end());

    std::string pieces_raw;
    for (std::size_t off = 0; off < combined.size(); off += piece_length) {
        const std::size_t len = std::min<std::size_t>(piece_length, combined.size() - off);
        const auto digest = harbour::Sha1Digest(std::span<const std::byte>(combined.data() + off, len));
        pieces_raw.append(reinterpret_cast<const char*>(digest.data()), digest.size());
    }

    auto make_file_dict = [](std::string name, std::size_t len) {
        harbour::BencodeList path;
        path.emplace_back(std::move(name));
        harbour::BencodeDict d;
        d.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(len)});
        d.emplace("path", harbour::BencodeValue{std::move(path)});
        return harbour::BencodeValue{std::move(d)};
    };

    harbour::BencodeList files;
    files.push_back(make_file_dict("wanted.bin", payload0.size()));
    files.push_back(make_file_dict("skipped.bin", payload1.size()));

    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("bundle")});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_length)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces_raw)});
    info.emplace("files", harbour::BencodeValue{std::move(files)});

    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    const auto torrent_bytes = harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
    return harbour::ParseTorrentBytes(torrent_bytes).value();
}

std::vector<harbour::DiskCompletion> WaitCompletions(
    harbour::DiskManager& mgr,
    harbour::Poller& poller,
    std::size_t min_count
) {
    std::vector<harbour::DiskCompletion> all;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (all.size() < min_count && std::chrono::steady_clock::now() < deadline) {
        (void)poller.Poll(std::chrono::milliseconds(50));
        auto batch = mgr.PopCompletions();
        all.insert(
            all.end(),
            std::make_move_iterator(batch.begin()),
            std::make_move_iterator(batch.end())
        );
    }
    return all;
}

} // namespace

TEST(StorageMapperTest, MapsMultiFilePieceBoundariesAndSkipMask) {
    const auto p0 = MakePattern(10000, 1);
    const auto p1 = MakePattern(15000, 2);
    const auto meta = BuildMultiFileMeta(p0, p1, 16384);

    harbour::PieceMapper mapper(meta);
    const auto slices = mapper.MapPieceRange(0, 0, 16384);
    ASSERT_EQ(slices.size(), 2U);
    EXPECT_EQ(slices[0].file_index, 0U);
    EXPECT_EQ(slices[0].file_offset, 0U);
    EXPECT_EQ(slices[0].length, 10000U);
    EXPECT_EQ(slices[1].file_index, 1U);
    EXPECT_EQ(slices[1].file_offset, 0U);
    EXPECT_EQ(slices[1].length, 6384U);

    const std::vector<harbour::FilePriority> prios{
        harbour::FilePriority::Normal,
        harbour::FilePriority::Skip
    };
    EXPECT_TRUE(mapper.IsPieceWanted(0, prios));
    EXPECT_TRUE(mapper.IsBoundaryPiece(0, prios));
    EXPECT_FALSE(mapper.IsPieceWanted(1, prios));
}

TEST(StorageCacheTest, EvictsLeastRecentlyUsedDirtyBlock) {
    harbour::BlockCache cache(32);
    auto evicted1 = cache.Put(0, 0, MakePattern(16, 1), true);
    EXPECT_TRUE(evicted1.empty());
    auto evicted2 = cache.Put(0, 16, MakePattern(16, 2), true);
    EXPECT_TRUE(evicted2.empty());

    // Touch (0, 0) so (0, 16) becomes LRU
    EXPECT_TRUE(cache.Get(0, 0).has_value());

    auto evicted3 = cache.Put(1, 0, MakePattern(16, 3), true);
    ASSERT_EQ(evicted3.size(), 1U);
    EXPECT_EQ(evicted3[0].piece, 0U);
    EXPECT_EQ(evicted3[0].offset, 16U);
}

TEST(StorageDiskManagerTest, VerifiesBoundaryPieceWithoutCreatingSkippedFile) {
    const auto dir = std::filesystem::temp_directory_path() / "harbour_storage_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto p0 = MakePattern(10000, 11);
    const auto p1 = MakePattern(15000, 22);
    const auto meta = BuildMultiFileMeta(p0, p1, 16384);

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    harbour::DiskManager disk(2, 65536, [&poller] { poller->WakeUp(); });
    const std::vector<harbour::FilePriority> prios{
        harbour::FilePriority::Normal,
        harbour::FilePriority::Skip
    };
    ASSERT_TRUE(disk.RegisterTorrent(1, meta, dir, prios).has_value());

    std::vector<std::byte> piece0;
    piece0.insert(piece0.end(), p0.begin(), p0.end());
    piece0.insert(piece0.end(), p1.begin(), p1.begin() + 6384);

    disk.AsyncWriteBlock(1, 0, 0, std::vector<std::byte>(piece0.begin(), piece0.begin() + 8192));
    disk.AsyncWriteBlock(1, 0, 8192, std::vector<std::byte>(piece0.begin() + 8192, piece0.end()));
    disk.AsyncVerifyPiece(1, 0);

    const auto completions = WaitCompletions(disk, *poller, 3);
    bool verified_ok = false;
    for (const auto& c : completions) {
        if (const auto* vr = std::get_if<harbour::DiskVerifyResult>(&c)) {
            verified_ok = vr->passed;
        }
    }
    EXPECT_TRUE(verified_ok);

    disk.AsyncFlushTorrent(1);
    (void)WaitCompletions(disk, *poller, 1);

    EXPECT_TRUE(std::filesystem::exists(dir / "bundle" / "wanted.bin"));
    EXPECT_FALSE(std::filesystem::exists(dir / "bundle" / "skipped.bin"));

    // Flip 1 byte on wanted.bin and confirm verification fails
    {
        auto f = harbour::NativeFile::OpenReadWrite(dir / "bundle" / "wanted.bin", false);
        ASSERT_TRUE(f.has_value());
        std::array<std::byte, 1> bad{std::byte{0xFF}};
        if (p0[0] == std::byte{0xFF}) bad[0] = std::byte{0x00};
        ASSERT_TRUE(f->WriteAt(0, bad).has_value());
        ASSERT_TRUE(f->Flush().has_value());
    }
    disk.ClearPieceCache(1, 0);
    disk.AsyncVerifyPiece(1, 0);
    const auto fail_comps = WaitCompletions(disk, *poller, 1);
    ASSERT_EQ(fail_comps.size(), 1U);
    const auto* vr_fail = std::get_if<harbour::DiskVerifyResult>(&fail_comps[0]);
    ASSERT_NE(vr_fail, nullptr);
    EXPECT_FALSE(vr_fail->passed);

    disk.UnregisterTorrent(1);
    std::filesystem::remove_all(dir);
}

TEST(StorageDiskManagerTest, MovesTorrentFilesAndPreservesVerification) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_move_storage_test";
    const auto src_dir = root / "src";
    const auto dst_dir = root / "dst";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(src_dir);

    const auto p0 = MakePattern(10000, 31);
    const auto p1 = MakePattern(15000, 44);
    const auto meta = BuildMultiFileMeta(p0, p1, 16384);

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    harbour::DiskManager disk(2, 65536, [&poller] { poller->WakeUp(); });
    const std::vector<harbour::FilePriority> prios{
        harbour::FilePriority::Normal,
        harbour::FilePriority::Skip
    };
    ASSERT_TRUE(disk.RegisterTorrent(1, meta, src_dir, prios).has_value());

    std::vector<std::byte> piece0;
    piece0.insert(piece0.end(), p0.begin(), p0.end());
    piece0.insert(piece0.end(), p1.begin(), p1.begin() + 6384);

    disk.AsyncWriteBlock(1, 0, 0, std::vector<std::byte>(piece0.begin(), piece0.begin() + 8192));
    disk.AsyncWriteBlock(1, 0, 8192, std::vector<std::byte>(piece0.begin() + 8192, piece0.end()));
    (void)WaitCompletions(disk, *poller, 2);

    disk.AsyncMoveTorrent(1, dst_dir);
    const auto move_comps = WaitCompletions(disk, *poller, 1);
    ASSERT_EQ(move_comps.size(), 1U);
    const auto* mr = std::get_if<harbour::DiskMoveResult>(&move_comps[0]);
    ASSERT_NE(mr, nullptr);
    EXPECT_FALSE(mr->error.has_value());
    EXPECT_FALSE(std::filesystem::exists(src_dir / "bundle" / "wanted.bin"));
    EXPECT_TRUE(std::filesystem::exists(dst_dir / "bundle" / "wanted.bin"));

    disk.AsyncCheckExistingData(1);
    const auto check_comps = WaitCompletions(disk, *poller, 1);
    ASSERT_EQ(check_comps.size(), 1U);
    const auto* cr = std::get_if<harbour::DiskCheckResult>(&check_comps[0]);
    ASSERT_NE(cr, nullptr);
    ASSERT_TRUE(cr->have_pieces.has_value());
    EXPECT_TRUE((*cr->have_pieces)[0]);

    disk.UnregisterTorrent(1);
    std::filesystem::remove_all(root);
}
