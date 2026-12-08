#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <vector>

#include "net/web_seed_manager.hpp"
#include "swarm/piece_picker.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {
namespace {

TEST(WebSeedUnitTest, ParsesUrlListFromTorrentAndMagnetAndCreateTorrent) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_ws_unit";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "dir");

    const std::string data(32768U, 'W');
    {
        std::ofstream out(root / "dir" / "my file.bin", std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    TorrentCreateOptions opts;
    opts.source_path = root / "dir";
    opts.piece_length = 16384U;
    opts.web_seeds = {"http://cdn1.example.com/files", "https://cdn2.example.com/mirror/"};

    auto created = CreateTorrentBytes(opts);
    ASSERT_TRUE(created.has_value());

    auto meta = ParseTorrentBytes(*created);
    ASSERT_TRUE(meta.has_value());
    ASSERT_EQ(meta->web_seeds.size(), 2U);
    EXPECT_EQ(meta->web_seeds[0], "http://cdn1.example.com/files");
    EXPECT_EQ(meta->web_seeds[1], "https://cdn2.example.com/mirror/");

    EXPECT_EQ(
        ResolveWebSeedUrl("http://cdn1.example.com/files", *meta, 0U),
        "http://cdn1.example.com/files/dir/my%20file.bin"
    );

    auto magnet = ParseMagnetUri(
        "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567"
        "&ws=http%3A%2F%2Fmirror.local%2Ffile.iso"
    );
    ASSERT_TRUE(magnet.has_value());
    ASSERT_EQ(magnet->web_seeds.size(), 1U);
    EXPECT_EQ(magnet->web_seeds[0], "http://mirror.local/file.iso");

    std::filesystem::remove_all(root);
}

TEST(WebSeedUnitTest, ResolvesSingleFileUrlWithAndWithoutTrailingSlash) {
    TorrentMeta single;
    single.name = "linux image.iso";
    single.total_length = 16384U;
    single.piece_length = 16384U;
    single.files.push_back(
        TorrentFileEntry{std::filesystem::path("linux image.iso"), 16384U, 0U, false, std::nullopt, 0U}
    );

    EXPECT_EQ(
        ResolveWebSeedUrl("http://cdn.local/isos/linux%20image.iso", single, 0U),
        "http://cdn.local/isos/linux%20image.iso"
    );
    EXPECT_EQ(
        ResolveWebSeedUrl("http://cdn.local/isos/", single, 0U),
        "http://cdn.local/isos/linux%20image.iso"
    );
}

TEST(WebSeedUnitTest, PiecePickerReservesWholePieceAndCancelsCleanly) {
    TorrentMeta meta;
    meta.name = "test.bin";
    meta.total_length = 65536U;
    meta.piece_length = 32768U;
    meta.piece_hashes.resize(2U);
    meta.files.push_back(
        TorrentFileEntry{std::filesystem::path("test.bin"), 65536U, 0U, false, std::nullopt, 0U}
    );

    PiecePicker picker(meta, {false, false}, {FilePriority::Normal});
    constexpr std::uint64_t kWsId = 0x8000000000000000ULL;
    const auto p0 = picker.PickWholePieceForWebSeed(kWsId);
    ASSERT_TRUE(p0.has_value());
    EXPECT_EQ(*p0, 0U);

    // Peer wire should skip piece 0 because all blocks are reserved by WebSeed
    const auto peer_blocks = picker.PickNextBlocks(1U, {true, true}, 2U);
    ASSERT_FALSE(peer_blocks.empty());
    EXPECT_EQ(peer_blocks[0].piece, 1U);

    picker.CancelPieceRequests(0U, kWsId);
    const auto p0_again = picker.PickWholePieceForWebSeed(kWsId);
    ASSERT_TRUE(p0_again.has_value());
    EXPECT_EQ(*p0_again, 0U);
}

TEST(WebSeedUnitTest, ResumeDataRoundTripsRateLimitsAndWebSeeds) {
    ResumeData r;
    r.info_hash[0] = std::byte{0xAB};
    r.download_limit_bps = 102400ULL;
    r.upload_limit_bps = 51200ULL;
    r.web_seeds = {"http://seed.local/a"};

    const auto enc = EncodeResumeData(r);
    const auto dec = DecodeResumeData(enc);
    ASSERT_TRUE(dec.has_value());
    EXPECT_EQ(dec->download_limit_bps, 102400ULL);
    EXPECT_EQ(dec->upload_limit_bps, 51200ULL);
    EXPECT_EQ(dec->web_seeds, r.web_seeds);
}

} // namespace
} // namespace harbour
