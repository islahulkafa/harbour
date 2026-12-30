#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bencode/bencode.hpp"
#include "core/version.hpp"
#include "crypto/sha1.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

std::string BytesToStr(std::span<const std::byte> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::vector<std::byte> MakeSingleFileTorrent(std::string_view name, std::uint64_t length,
                                             std::uint32_t piece_length,
                                             std::string_view payload_for_hash,
                                             bool is_private = false) {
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

TEST(TorrentMetaTest, RejectsDuplicateV1Paths) {
    const std::string info = "d5:filesld6:lengthi0e4:pathl1:aeed6:lengthi0e4:pathl1:aeee"
                             "4:name1:x12:piece lengthi1e6:pieces0:e";
    const auto result = harbour::ParseInfoDictionary(std::as_bytes(std::span(info)));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, harbour::ErrorCode::ParseError);
    EXPECT_EQ(result.error().message, "Duplicate file path in torrent");
}

TEST(TorrentMetaTest, RejectsV2PieceCountBeyondRepresentation) {
    const std::string raw_info =
        "d9:file treed1:xd0:d6:lengthi70368744177664e11:pieces root32:"
        "01234567890123456789012345678901"
        "eee12:meta versioni2e4:name1:x12:piece lengthi16384ee";
    const auto result = harbour::ParseInfoDictionary(std::as_bytes(std::span(raw_info)));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, harbour::ErrorCode::OutOfRange);
}

TEST(TorrentMetaTest, PreservesLastDuplicateInfoVerbatimOnExport) {
    const std::string last_info = "d6:pieces0:4:name1:x6:lengthi0e12:piece lengthi1ee";
    const std::string input = "d4:infode4:info" + last_info + "e";
    const auto meta = harbour::ParseTorrentBytes(std::as_bytes(std::span(input)));
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(BytesToStr(meta->raw_info_bytes), last_info);
    EXPECT_EQ(meta->info_hash, harbour::Sha1Digest(last_info));
    const auto encoded = harbour::ExportTorrentBytes(*meta);
    ASSERT_TRUE(encoded.has_value());
    EXPECT_TRUE(BytesToStr(*encoded).ends_with("4:info" + last_info + "e"));
}

TEST(ResumeDataTest, RoundTripsLargeBackedBitfield) {
    harbour::ResumeData input;
    input.have_pieces.resize(16777217U);
    input.have_pieces.back() = true;
    const auto decoded = harbour::DecodeResumeData(harbour::EncodeResumeData(input));
    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->have_pieces.size(), input.have_pieces.size());
    EXPECT_FALSE(decoded->have_pieces[16777215U]);
    EXPECT_TRUE(decoded->have_pieces.back());
}

TEST(ResumeDataTest, RejectsPieceCountAboveAllocationCap) {
    const std::string data = "d9:info_hash20:01234567890123456789"
                             "11:piece_counti16777217e6:pieces0:e";
    const auto result = harbour::DecodeResumeData(std::as_bytes(std::span(data)));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, harbour::ErrorCode::OutOfRange);
}

TEST(ResumeDataTest, ZeroFillsShortBitfieldAndAcceptsUnknownKeys) {
    const std::string data = "d9:info_hash20:01234567890123456789"
                             "11:piece_counti9e6:pieces1:\xA0" "7:unknowni4ee";
    const auto result = harbour::DecodeResumeData(std::as_bytes(std::span(data)));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->have_pieces,
              (std::vector<bool>{true, false, true, false, false, false, false, false, false}));
    EXPECT_DOUBLE_EQ(result->seed_ratio_override, -1.0);
    EXPECT_EQ(result->seed_time_override_minutes, -1);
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

TEST(ResumeDataTest, OptionalTimestamps) {
    harbour::ResumeData data;
    const auto encoded = harbour::EncodeResumeData(data);
    const auto legacy = harbour::DecodeResumeData(encoded);
    ASSERT_TRUE(legacy.has_value());
    EXPECT_EQ(legacy->added_unix_time, 0);
    EXPECT_EQ(legacy->completed_unix_time, 0);

    auto value = harbour::DecodeBencode(encoded);
    ASSERT_TRUE(value.has_value());
    auto* dict = value->AsDictMut();
    ASSERT_NE(dict, nullptr);
    EXPECT_FALSE(dict->contains("added_unix_time"));
    EXPECT_FALSE(dict->contains("completed_unix_time"));
    dict->emplace("added_unix_time", harbour::BencodeValue{std::int64_t{-1}});
    dict->emplace("completed_unix_time", harbour::BencodeValue{std::string{"invalid"}});
    const auto invalid = harbour::DecodeResumeData(harbour::EncodeBencode(*value));
    ASSERT_TRUE(invalid.has_value());
    EXPECT_EQ(invalid->added_unix_time, 0);
    EXPECT_EQ(invalid->completed_unix_time, 0);

    data.added_unix_time = 3100000000LL;
    data.completed_unix_time = 3100000100LL;
    const auto decoded = harbour::DecodeResumeData(harbour::EncodeResumeData(data));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->added_unix_time, data.added_unix_time);
    EXPECT_EQ(decoded->completed_unix_time, data.completed_unix_time);
}

TEST(MagnetUriTest, FormatsAndRoundTripsMagnetUri) {
    harbour::InfoHash hash{};
    for (std::size_t i = 0; i < hash.size(); ++i) {
        hash[i] = static_cast<std::byte>(i + 1U);
    }
    const std::vector<std::string> trackers{"https://tracker.example/announce?pass=1&x=2",
                                            "udp://open.stealth.si:80/announce"};
    const std::string uri = harbour::FormatMagnetUri(hash, "Linux Mint 22.1", trackers);
    auto parsed = harbour::ParseMagnetUri(uri);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->info_hash, hash);
    EXPECT_EQ(parsed->display_name, "Linux Mint 22.1");
    EXPECT_EQ(parsed->trackers, trackers);
}

TEST(MagnetUriTest, ParsesAndFormatsBep53SelectOnlyWithPadFiles) {
    harbour::InfoHash hash{};
    hash[0] = std::byte{0xAB};
    const std::vector<harbour::MagnetFileRange> ranges{{0U, 0U}, {2U, 4U}};
    const std::string uri = harbour::FormatMagnetUri(hash, "Pkg", {}, ranges);
    EXPECT_NE(uri.find("&so=0,2-4"), std::string::npos);

    auto parsed = harbour::ParseMagnetUri(uri + "&so=3-5,9-2,bad");
    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->select_only.size(), 2U);
    EXPECT_EQ(parsed->select_only[0], (harbour::MagnetFileRange{0U, 0U}));
    EXPECT_EQ(parsed->select_only[1], (harbour::MagnetFileRange{2U, 5U}));

    harbour::TorrentMeta meta;
    meta.files.resize(5U);
    meta.files[1].is_pad = true;
    const auto prios =
        harbour::BuildFilePrioritiesFromMagnet(meta, std::array{harbour::MagnetFileRange{0U, 2U}});
    EXPECT_EQ(prios[0], harbour::FilePriority::Normal);
    EXPECT_EQ(prios[1], harbour::FilePriority::Skip);
    EXPECT_EQ(prios[2], harbour::FilePriority::Normal);
    EXPECT_EQ(prios[3], harbour::FilePriority::Skip);
    EXPECT_EQ(prios[4], harbour::FilePriority::Skip);

    const auto round_trip = harbour::ComputeMagnetSelectOnlyRanges(meta, prios);
    ASSERT_EQ(round_trip.size(), 2U);
    EXPECT_EQ(round_trip[0], (harbour::MagnetFileRange{0U, 0U}));
    EXPECT_EQ(round_trip[1], (harbour::MagnetFileRange{2U, 2U}));
}

TEST(TorrentMetaTest, EncodedTorrentUsesCoreVersionCreatedBy) {
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("sample.bin")});
    info.emplace("length", harbour::BencodeValue{std::int64_t{1024}});
    info.emplace("piece length", harbour::BencodeValue{std::int64_t{16384}});
    info.emplace("pieces", harbour::BencodeValue{std::string(20, 'A')});
    const auto raw_info = harbour::EncodeBencode(harbour::BencodeValue{std::move(info)});

    harbour::TorrentMeta meta;
    meta.name = "sample.bin";
    meta.total_length = 1024U;
    meta.piece_length = 16384U;
    meta.raw_info_bytes = raw_info;
    meta.info_hash = harbour::Sha1Digest(raw_info);

    const auto encoded = harbour::ExportTorrentBytes(meta);
    ASSERT_TRUE(encoded.has_value());
    const auto decoded = harbour::DecodeBencode(*encoded);
    ASSERT_TRUE(decoded.has_value());
    const auto* dict = decoded->AsDict();
    ASSERT_NE(dict, nullptr);
    const auto it = dict->find("created by");
    ASSERT_NE(it, dict->end());
    ASSERT_TRUE(it->second.IsBytes());
    EXPECT_EQ(*it->second.AsBytes(), "Harbour/" + std::string(harbour::CoreVersion()));
}
