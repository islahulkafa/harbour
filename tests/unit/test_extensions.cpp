#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "peer/extension_protocol.hpp"
#include "platform/endpoint.hpp"
#include "torrent/torrent_meta.hpp"

TEST(ExtensionProtocolTest, EncodesAndParsesBep10HandshakeRespectingPrivateFlag) {
    const auto pub_hs = harbour::EncodeExtendedHandshake(51413, 32768, false, true);
    auto parsed_pub = harbour::ParseExtendedHandshake(pub_hs);
    ASSERT_TRUE(parsed_pub.has_value());
    EXPECT_TRUE(parsed_pub->ut_metadata_id.has_value());
    EXPECT_TRUE(parsed_pub->ut_pex_id.has_value());
    EXPECT_EQ(parsed_pub->metadata_size, 32768U);
    EXPECT_EQ(parsed_pub->listen_port, 51413U);

    // BEP 27: private=1 MUST suppress ut_pex from extended handshake
    const auto priv_hs = harbour::EncodeExtendedHandshake(51413, 32768, true, true);
    auto parsed_priv = harbour::ParseExtendedHandshake(priv_hs);
    ASSERT_TRUE(parsed_priv.has_value());
    EXPECT_TRUE(parsed_priv->ut_metadata_id.has_value());
    EXPECT_FALSE(parsed_priv->ut_pex_id.has_value());
}

TEST(ExtensionProtocolTest, ReassemblesMetadataAndRejectsHashMismatch) {
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("meta.bin")});
    info.emplace("length", harbour::BencodeValue{std::int64_t{2048}});
    info.emplace("piece length", harbour::BencodeValue{std::int64_t{16384}});
    const std::string fake_hash(20, 'A');
    info.emplace("pieces", harbour::BencodeValue{fake_hash});
    const auto raw_info = harbour::EncodeBencode(harbour::BencodeValue{std::move(info)});
    const auto expected_hash = harbour::Sha1Digest(raw_info);

    // Force multi-piece (>= 2 pieces) test by using a 17 KiB raw info dict or testing piece slicing
    std::vector<std::byte> large_raw(20000, std::byte{'Z'});
    // For real ParseInfoDictionary verification, test 1-piece valid info dict AND mismatch rejection:
    harbour::MetadataFetcher fetcher(expected_hash);
    fetcher.SetTotalSize(static_cast<std::uint32_t>(raw_info.size()));
    const auto reqs = fetcher.PickRequests(1, 2);
    ASSERT_EQ(reqs.size(), 1U);
    EXPECT_EQ(reqs[0], 0U);

    // Feed tampered bytes first -> must reject
    auto bad_info = raw_info;
    bad_info[0] = std::byte{'l'};
    auto bad_res = fetcher.OnPieceData(0, bad_info);
    EXPECT_FALSE(bad_res.has_value());

    // Feed valid bytes -> completes and parses TorrentMeta
    auto good_res = fetcher.OnPieceData(0, raw_info);
    ASSERT_TRUE(good_res.has_value());
    ASSERT_TRUE(good_res->has_value());
    EXPECT_EQ((*good_res)->name, "meta.bin");
    EXPECT_EQ((*good_res)->info_hash, expected_hash);
}

TEST(ExtensionProtocolTest, ComputesPexDeltasAndCapsAt50Peers) {
    harbour::PexState state;
    std::vector<harbour::Endpoint> batch1;
    for (std::uint16_t i = 1; i <= 60; ++i) {
        batch1.push_back(harbour::Endpoint{
            harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, static_cast<std::uint8_t>(i)}),
            static_cast<std::uint16_t>(6881 + i)
        });
    }
    const auto msg1 = state.BuildDeltaMessage(batch1);
    ASSERT_TRUE(msg1.has_value());
    const auto parsed1 = harbour::ParsePexMessage(*msg1);
    ASSERT_TRUE(parsed1.has_value());
    EXPECT_EQ(parsed1->added.size(), 50U); // BEP 11 cap at 50 peers per delta
    EXPECT_TRUE(parsed1->dropped.empty());
}
