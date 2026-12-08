#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::string BytesToStr(std::span<const std::byte> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::vector<std::byte> MakeSingleFileTorrent(
    std::string_view name,
    std::uint64_t length,
    std::uint32_t piece_length,
    std::string_view payload_for_hash,
    bool is_private = false
) {
    const auto hash = harbour::Sha1Digest(payload_for_hash);
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string(name)});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(length)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_length)});
    info.emplace("pieces", harbour::BencodeValue{BytesToStr(hash)});
    if (is_private) {
        info.emplace("private", harbour::BencodeValue{std::int64_t{1}});
    }

    harbour::BencodeList tier1;
    tier1.emplace_back(std::string("http://tracker1.test/announce"));
    tier1.emplace_back(std::string("udp://tracker2.test:6969/announce"));
    harbour::BencodeList announce_list;
    announce_list.emplace_back(std::move(tier1));

    harbour::BencodeDict root;
    root.emplace("announce", harbour::BencodeValue{std::string("http://tracker1.test/announce")});
    root.emplace("announce-list", harbour::BencodeValue{std::move(announce_list)});
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
}

} // namespace

TEST(TorrentMetaTest, ParsesSingleFileAndPrivateFlag) {
    const auto bytes = MakeSingleFileTorrent("hello.bin", 1024, 16384, "payload", true);
    auto meta = harbour::ParseTorrentBytes(bytes);
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->name, "hello.bin");
    EXPECT_EQ(meta->total_length, 1024U);
    EXPECT_EQ(meta->piece_length, 16384U);
    EXPECT_EQ(meta->PieceCount(), 1U);
    EXPECT_EQ(meta->PieceSize(0), 1024U);
    EXPECT_TRUE(meta->is_private);
    ASSERT_EQ(meta->files.size(), 1U);
    EXPECT_EQ(meta->files[0].relative_path.generic_string(), "hello.bin");
    ASSERT_EQ(meta->tracker_tiers.size(), 1U);
    EXPECT_EQ(meta->tracker_tiers[0].size(), 2U);
    EXPECT_EQ(meta->info_hash, harbour::Sha1Digest(meta->raw_info_bytes));
}

TEST(TorrentMetaTest, RejectsPathTraversalAndCollisions) {
    auto make_multi = [](std::vector<std::string> path_parts) {
        harbour::BencodeList path_list;
        for (const auto& part : path_parts) {
            path_list.emplace_back(part);
        }
        harbour::BencodeDict file_dict;
        file_dict.emplace("length", harbour::BencodeValue{std::int64_t{100}});
        file_dict.emplace("path", harbour::BencodeValue{std::move(path_list)});

        harbour::BencodeList files;
        files.emplace_back(std::move(file_dict));

        const auto hash = harbour::Sha1Digest("x");
        harbour::BencodeDict info;
        info.emplace("name", harbour::BencodeValue{std::string("pkg")});
        info.emplace("piece length", harbour::BencodeValue{std::int64_t{16384}});
        info.emplace("pieces", harbour::BencodeValue{BytesToStr(hash)});
        info.emplace("files", harbour::BencodeValue{std::move(files)});

        harbour::BencodeDict root;
        root.emplace("info", harbour::BencodeValue{std::move(info)});
        return harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
    };

    EXPECT_FALSE(harbour::ParseTorrentBytes(make_multi({"..", "evil.txt"})).has_value());
    EXPECT_FALSE(harbour::ParseTorrentBytes(make_multi({"/abs", "evil.txt"})).has_value());
    EXPECT_FALSE(harbour::ParseTorrentBytes(make_multi({"C:", "evil.txt"})).has_value());
    EXPECT_FALSE(harbour::ParseTorrentBytes(make_multi({"", "evil.txt"})).has_value());
    EXPECT_FALSE(harbour::ParseTorrentBytes(make_multi({std::string("a\0b", 3)})).has_value());
}

TEST(MagnetUriTest, ParsesHexAndBase32InfoHashes) {
    const std::string hex_uri =
        "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567"
        "&dn=Ubuntu%20ISO&tr=udp%3A%2F%2Ftracker.test%3A6969&x.pe=127.0.0.1:6881";
    auto parsed_hex = harbour::ParseMagnetUri(hex_uri);
    ASSERT_TRUE(parsed_hex.has_value());
    EXPECT_EQ(parsed_hex->display_name, "Ubuntu ISO");
    ASSERT_EQ(parsed_hex->trackers.size(), 1U);
    EXPECT_EQ(parsed_hex->trackers[0], "udp://tracker.test:6969");
    ASSERT_EQ(parsed_hex->peer_hints.size(), 1U);
    EXPECT_EQ(parsed_hex->peer_hints[0], "127.0.0.1:6881");

    // Base32 for 20 zero bytes is 32 'A's
    const std::string b32_uri = "magnet:?xt=urn:btih:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    auto parsed_b32 = harbour::ParseMagnetUri(b32_uri);
    ASSERT_TRUE(parsed_b32.has_value());
    for (std::byte b : parsed_b32->info_hash) {
        EXPECT_EQ(b, std::byte{0});
    }

    EXPECT_FALSE(harbour::ParseMagnetUri("http://example.com").has_value());
    EXPECT_FALSE(harbour::ParseMagnetUri("magnet:?xt=urn:btih:1234").has_value());
}

TEST(ResumeDataTest, RoundTripsBitfieldPrioritiesAndStats) {
    harbour::ResumeData orig;
    orig.info_hash.fill(std::byte{0x42});
    orig.name = "linux.iso";
    orig.save_path = "C:/Downloads";
    orig.have_pieces = {true, false, true, true, false};
    orig.file_priorities = {harbour::FilePriority::Normal, harbour::FilePriority::Skip};
    orig.uploaded_bytes = 123456;
    orig.downloaded_bytes = 654321;
    orig.paused = true;
    orig.sequential = true;
    orig.trackers = {"https://tracker.test/announce"};
    orig.saved_unix_time = 1765000000;

    const auto encoded = harbour::EncodeResumeData(orig);
    auto decoded = harbour::DecodeResumeData(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->info_hash, orig.info_hash);
    EXPECT_EQ(decoded->name, orig.name);
    EXPECT_EQ(decoded->save_path, orig.save_path);
    EXPECT_EQ(decoded->have_pieces, orig.have_pieces);
    EXPECT_EQ(decoded->file_priorities, orig.file_priorities);
    EXPECT_EQ(decoded->uploaded_bytes, orig.uploaded_bytes);
    EXPECT_EQ(decoded->downloaded_bytes, orig.downloaded_bytes);
    EXPECT_EQ(decoded->paused, orig.paused);
    EXPECT_EQ(decoded->sequential, orig.sequential);
    EXPECT_EQ(decoded->trackers, orig.trackers);
    EXPECT_EQ(decoded->saved_unix_time, orig.saved_unix_time);
}

TEST(MagnetUriTest, FormatsAndRoundTripsMagnetUri) {
    harbour::InfoHash hash{};
    for (std::size_t i = 0; i < hash.size(); ++i) {
        hash[i] = static_cast<std::byte>(i + 1U);
    }
    const std::vector<std::string> trackers{
        "https://tracker.example/announce?pass=1&x=2",
        "udp://open.stealth.si:80/announce"
    };
    const std::string uri = harbour::FormatMagnetUri(hash, "Linux Mint 22.1", trackers);
    auto parsed = harbour::ParseMagnetUri(uri);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->info_hash, hash);
    EXPECT_EQ(parsed->display_name, "Linux Mint 22.1");
    EXPECT_EQ(parsed->trackers, trackers);
}
