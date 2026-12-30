#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "bencode/bencode.hpp"
#include "core/version.hpp"
#include "crypto/sha1.hpp"
#include "peer/extension_protocol.hpp"
#include "peer/peer_client_id.hpp"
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
    EXPECT_EQ(parsed_pub->client_version, "Harbour " + std::string(harbour::CoreVersion()));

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
    // For real ParseInfoDictionary verification, test 1-piece valid info dict AND mismatch
    // rejection:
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
            static_cast<std::uint16_t>(6881 + i)});
    }
    const auto msg1 = state.BuildDeltaMessage(batch1);
    ASSERT_TRUE(msg1.has_value());
    const auto parsed1 = harbour::ParsePexMessage(*msg1);
    ASSERT_TRUE(parsed1.has_value());
    EXPECT_EQ(parsed1->added.size(), 50U); // BEP 11 cap at 50 peers per delta
    EXPECT_TRUE(parsed1->dropped.empty());
}

TEST(ExtensionProtocolTest, EncodesAndParsesBep55HolepunchMessages) {
    // Extended handshake only includes ut_holepunch when enable_holepunch && !is_private
    const auto hs_on = harbour::EncodeExtendedHandshake(51413, 0, false, true, true);
    const auto p_on = harbour::ParseExtendedHandshake(hs_on);
    ASSERT_TRUE(p_on.has_value());
    EXPECT_EQ(p_on->ut_holepunch_id, harbour::kLocalUtHolepunchId);

    const auto hs_priv = harbour::EncodeExtendedHandshake(51413, 0, true, true, true);
    const auto p_priv = harbour::ParseExtendedHandshake(hs_priv);
    ASSERT_TRUE(p_priv.has_value());
    EXPECT_FALSE(p_priv->ut_holepunch_id.has_value());

    // IPv4 Rendezvous round-trip (12 bytes)
    const harbour::HolepunchMessage v4_msg{
        harbour::HolepunchMsgType::Rendezvous,
        harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{203, 0, 113, 42}), 51413},
        harbour::HolepunchError::None};
    const auto v4_raw = harbour::EncodeHolepunchMessage(v4_msg);
    ASSERT_EQ(v4_raw.size(), 12U);
    const auto v4_parsed = harbour::ParseHolepunchMessage(v4_raw);
    ASSERT_TRUE(v4_parsed.has_value());
    EXPECT_EQ(v4_parsed->type, harbour::HolepunchMsgType::Rendezvous);
    EXPECT_EQ(v4_parsed->endpoint, v4_msg.endpoint);
    EXPECT_EQ(v4_parsed->error, harbour::HolepunchError::None);

    // IPv6 Error round-trip (24 bytes) for each error code
    for (auto err : {harbour::HolepunchError::NoSuchPeer, harbour::HolepunchError::NotConnected,
                     harbour::HolepunchError::NoSupport, harbour::HolepunchError::NoSelf}) {
        const harbour::HolepunchMessage v6_msg{
            harbour::HolepunchMsgType::Error,
            harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 6881}, err};
        const auto v6_raw = harbour::EncodeHolepunchMessage(v6_msg);
        ASSERT_EQ(v6_raw.size(), 24U);
        const auto v6_parsed = harbour::ParseHolepunchMessage(v6_raw);
        ASSERT_TRUE(v6_parsed.has_value());
        EXPECT_EQ(v6_parsed->type, harbour::HolepunchMsgType::Error);
        EXPECT_EQ(v6_parsed->endpoint, v6_msg.endpoint);
        EXPECT_EQ(v6_parsed->error, err);
    }

    // Reject truncated, oversized, invalid msg_type, and invalid addr_type
    EXPECT_FALSE(harbour::ParseHolepunchMessage(std::span<const std::byte>(v4_raw).subspan(0, 11))
                     .has_value());
    auto bad_type = v4_raw;
    bad_type[0] = std::byte{9};
    EXPECT_FALSE(harbour::ParseHolepunchMessage(bad_type).has_value());
    auto bad_addr = v4_raw;
    bad_addr[1] = std::byte{2};
    EXPECT_FALSE(harbour::ParseHolepunchMessage(bad_addr).has_value());
}

TEST(ExtensionProtocolTest, PreservesMetadataBytesAfterBencodePrefix) {
    constexpr std::string_view prefix = "d8:msg_typei1e5:piecei2e10:total_sizei32771ee";
    constexpr std::array payload{std::byte{0}, std::byte{'e'}, std::byte{0xff}};
    const auto prefix_bytes = std::as_bytes(std::span(prefix));
    std::vector<std::byte> packet(prefix_bytes.begin(), prefix_bytes.end());
    packet.insert(packet.end(), payload.begin(), payload.end());

    const auto parsed = harbour::ParseMetadataMessage(packet);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->type, harbour::MetadataMsgType::Data);
    EXPECT_EQ(parsed->piece, 2U);
    EXPECT_EQ(parsed->total_size, 32771U);
    EXPECT_EQ(parsed->data, (std::vector<std::byte>{payload.begin(), payload.end()}));

    EXPECT_EQ(harbour::EncodeMetadataData(2U, 32771U, payload), packet);
}

TEST(PeerClientIdTest, DecodesBep10AzureusShadowAndMainlineIds) {
    auto make_id = [](std::string_view s) {
        std::array<std::byte, 20> id{};
        for (std::size_t i = 0; i < s.size() && i < id.size(); ++i) {
            id[i] = static_cast<std::byte>(static_cast<unsigned char>(s[i]));
        }
        return id;
    };

    const auto qb = make_id("-qB4650-123456789012");
    EXPECT_EQ(harbour::DecodePeerClientName(qb), "qBittorrent 4.6.5");
    EXPECT_EQ(harbour::DecodePeerClientName(qb, "  qBittorrent/4.6.5\r\n"), "qBittorrent/4.6.5");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-TR4050-abcdefghijkl")), "Transmission 4.0.5");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-LT20A0-abcdefghijkl")), "libtorrent 2.0.10");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-HB0001-abcdefghijkl")), "Harbour 0.0.0.1");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-DE211s-abcdefghijkl")), "Deluge 2.1.1.54");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("T03I---abcdefghijklm")), "BitTornado 0.3.18");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("M4-3-6--abcdefghijkl")), "Mainline 4.3.6");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-ZZ1234-abcdefghijkl")), "ZZ1234");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("\x01\x02\x03\x04\x05\x06\x07\x08")),
              "Unknown");
    // Non-printable / whitespace-only ext_client_version falls back to peer_id.
    EXPECT_EQ(harbour::DecodePeerClientName(qb, "\x01\x02\r\n   \t"), "qBittorrent 4.6.5");
    // Very long ext_client_version is truncated to 64 chars.
    const std::string long_ver(100U, 'X');
    EXPECT_EQ(harbour::DecodePeerClientName(qb, long_ver).size(), 64U);
    // Azureus-style ID with non-base62 version characters stops cleanly at invalid char.
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-qB4!50-abcdefghijkl")), "qBittorrent 4");
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-qB!!!!-abcdefghijkl")), "qBittorrent");
    // Unknown Azureus code with only non-printable chars returns "Unknown".
    EXPECT_EQ(harbour::DecodePeerClientName(make_id("-\x01\x02\x03\x04\x05\x06-abcdefghijkl")),
              "Unknown");
}

TEST(ExtensionProtocolTest, EncodesAndParsesBep21UploadOnlyAndAnonymousMode) {
    const auto seed_hs = harbour::EncodeExtendedHandshake(51413U, 0U, false, true, false,
                                                          std::nullopt, 250U, true, false);
    const auto parsed_seed = harbour::ParseExtendedHandshake(seed_hs);
    ASSERT_TRUE(parsed_seed.has_value());
    EXPECT_TRUE(parsed_seed->upload_only);
    EXPECT_EQ(parsed_seed->listen_port, 51413U);
    EXPECT_FALSE(parsed_seed->client_version.empty());

    const auto anon_hs = harbour::EncodeExtendedHandshake(51413U, 0U, false, true, false,
                                                          std::nullopt, 250U, true, true);
    const auto parsed_anon = harbour::ParseExtendedHandshake(anon_hs);
    ASSERT_TRUE(parsed_anon.has_value());
    EXPECT_TRUE(parsed_anon->upload_only);
    EXPECT_EQ(parsed_anon->listen_port, 0U);
    EXPECT_TRUE(parsed_anon->client_version.empty());
}
