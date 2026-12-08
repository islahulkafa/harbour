#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bencode/bencode.hpp"

namespace {

std::span<const std::byte> AsBytes(std::string_view sv) {
    return {reinterpret_cast<const std::byte*>(sv.data()), sv.size()};
}

std::string BytesToString(std::span<const std::byte> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace

TEST(BencodeTest, DecodesAndEncodesCanonicalTypes) {
    const std::string input = "d3:bar4:spam3:fooli42ei-7eee";
    auto decoded = harbour::DecodeBencode(AsBytes(input));
    ASSERT_TRUE(decoded.has_value());

    const auto* dict = decoded->AsDict();
    ASSERT_NE(dict, nullptr);
    ASSERT_TRUE(dict->contains("bar"));
    ASSERT_TRUE(dict->contains("foo"));
    EXPECT_EQ(*dict->at("bar").AsBytes(), "spam");

    const auto* list = dict->at("foo").AsList();
    ASSERT_NE(list, nullptr);
    ASSERT_EQ(list->size(), 2U);
    EXPECT_EQ(*(*list)[0].AsInt(), 42);
    EXPECT_EQ(*(*list)[1].AsInt(), -7);

    const auto encoded = harbour::EncodeBencode(*decoded);
    EXPECT_EQ(BytesToString(encoded), input);
}

TEST(BencodeTest, RejectsMalformedInputs) {
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("i03e")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("i-0e")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("ie")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("i12eTRAILING")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("04:spam")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("9999999999999:abc")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("4:sp")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("li1e")).has_value());
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes("d3:keyi1e")).has_value());
}

TEST(BencodeTest, EnforcesMaxRecursionDepth) {
    std::string deep(70, 'l');
    deep += "i1e";
    deep += std::string(70, 'e');
    EXPECT_FALSE(harbour::DecodeBencode(AsBytes(deep), 64).has_value());
}

TEST(BencodeTest, ExtractsExactRawInfoSliceEvenWithNonCanonicalOrder) {
    // Non-canonical key order inside info dict ('z' before 'a') must be preserved verbatim in raw slice
    const std::string raw_info = "d1:zi1e1:a4:teste";
    const std::string torrent = "d8:announce4:http4:info" + raw_info + "e";

    auto parsed = harbour::DecodeTorrentWithRawInfo(AsBytes(torrent));
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(BytesToString(parsed->second), raw_info);
}
