#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stop_token>
#include <vector>

#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {
namespace {

TEST(TorrentCreatorTest, SelectsReasonablePieceLengths) {
    EXPECT_EQ(AutoSelectPieceLength(100ULL * 1024ULL), 16384U);
    EXPECT_EQ(AutoSelectPieceLength(50ULL * 1024ULL * 1024ULL), 65536U);
    EXPECT_GE(AutoSelectPieceLength(8ULL * 1024ULL * 1024ULL * 1024ULL), 4194304U);
}

TEST(TorrentCreatorTest, CreatesSingleAndMultiFileTorrentsAndSupportsCancel) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_creator_unit";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "bundle" / "sub");

    const std::string data_a(40000U, 'A');
    const std::string data_b(30000U, 'B');
    {
        std::ofstream oa(root / "bundle" / "a.bin", std::ios::binary);
        oa.write(data_a.data(), static_cast<std::streamsize>(data_a.size()));
        std::ofstream ob(root / "bundle" / "sub" / "b.bin", std::ios::binary);
        ob.write(data_b.data(), static_cast<std::streamsize>(data_b.size()));
    }

    TorrentCreateOptions opts;
    opts.source_path = root / "bundle";
    opts.tracker_tiers = {{"http://tracker1.local/announce"}, {"udp://tracker2.local:6969"}};
    opts.piece_length = 16384U;
    opts.version = TorrentVersion::V1;
    opts.is_private = true;
    opts.comment = "Created by test";

    std::uint64_t last_done = 0;
    std::uint64_t last_total = 0;
    auto created = CreateTorrentBytes(opts, [&](std::uint64_t done, std::uint64_t total) {
        last_done = done;
        last_total = total;
    });
    ASSERT_TRUE(created.has_value());
    EXPECT_EQ(last_done, 70000ULL);
    EXPECT_EQ(last_total, 70000ULL);

    auto meta = ParseTorrentBytes(*created);
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->name, "bundle");
    EXPECT_EQ(meta->piece_length, 16384U);
    EXPECT_EQ(meta->total_length, 70000ULL);
    EXPECT_TRUE(meta->is_private);
    ASSERT_EQ(meta->files.size(), 2U);
    EXPECT_EQ(meta->files[0].relative_path.generic_string(), "bundle/a.bin");
    EXPECT_EQ(meta->files[1].relative_path.generic_string(), "bundle/sub/b.bin");
    ASSERT_EQ(meta->tracker_tiers.size(), 2U);

    // Single file + cancellation check
    std::stop_source ss;
    ss.request_stop();
    TorrentCreateOptions single_opts;
    single_opts.source_path = root / "bundle" / "a.bin";
    auto cancelled = CreateTorrentBytes(single_opts, {}, ss.get_token());
    EXPECT_FALSE(cancelled.has_value());
    EXPECT_EQ(cancelled.error().code, ErrorCode::Cancelled);

    auto single_ok = CreateTorrentBytes(single_opts);
    ASSERT_TRUE(single_ok.has_value());
    auto single_meta = ParseTorrentBytes(*single_ok);
    ASSERT_TRUE(single_meta.has_value());
    EXPECT_EQ(single_meta->name, "a.bin");
    EXPECT_EQ(single_meta->total_length, 40000ULL);

    std::filesystem::remove_all(root);
}

} // namespace
} // namespace harbour
