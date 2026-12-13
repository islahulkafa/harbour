#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/inflate.hpp"
#include "dht/dht_security.hpp"
#include "dht/krpc_codec.hpp"
#include "dht/routing_table.hpp"
#include "net/web_seed_manager.hpp"
#include "peer/extension_protocol.hpp"
#include "tracker/http_client.hpp"

namespace {

[[nodiscard]] harbour::NodeId HexToNodeId(std::string_view hex) {
    harbour::NodeId id{};
    for (std::size_t i = 0U; i < 20U && (i * 2U + 1U) < hex.size(); ++i) {
        auto hex_val = [](char c) -> std::uint8_t {
            if (c >= '0' && c <= '9')
                return static_cast<std::uint8_t>(c - '0');
            if (c >= 'a' && c <= 'f')
                return static_cast<std::uint8_t>(10 + c - 'a');
            return static_cast<std::uint8_t>(10 + c - 'A');
        };
        id[i] = static_cast<std::byte>((hex_val(hex[i * 2U]) << 4U) | hex_val(hex[i * 2U + 1U]));
    }
    return id;
}

[[nodiscard]] std::uint32_t TestCrc32(std::span<const std::byte> data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::byte v : data) {
        crc ^= std::to_integer<std::uint8_t>(v);
        for (int i = 0; i < 8; ++i) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

[[nodiscard]] std::vector<std::byte> MakeStoredGzip(std::string_view text) {
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    const std::span<const std::byte> span(raw, text.size());
    std::vector<std::byte> gz{
        std::byte{0x1F}, std::byte{0x8B}, std::byte{0x08}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x03},
    };
    const std::uint16_t len = static_cast<std::uint16_t>(span.size());
    const std::uint16_t nlen = static_cast<std::uint16_t>(len ^ 0xFFFFU);
    gz.push_back(std::byte{0x01});
    gz.push_back(static_cast<std::byte>(len & 0xFFU));
    gz.push_back(static_cast<std::byte>((len >> 8U) & 0xFFU));
    gz.push_back(static_cast<std::byte>(nlen & 0xFFU));
    gz.push_back(static_cast<std::byte>((nlen >> 8U) & 0xFFU));
    gz.insert(gz.end(), span.begin(), span.end());
    const std::uint32_t crc = TestCrc32(span);
    const std::uint32_t isize = static_cast<std::uint32_t>(span.size());
    for (int i = 0; i < 4; ++i) {
        gz.push_back(static_cast<std::byte>((crc >> (i * 8)) & 0xFFU));
    }
    for (int i = 0; i < 4; ++i) {
        gz.push_back(static_cast<std::byte>((isize >> (i * 8)) & 0xFFU));
    }
    return gz;
}

TEST(DhtSecurityTest, VerifiesOfficialBep42VectorsAndExemptsLocalIps) {
    struct Vec {
        const char* ip;
        std::uint8_t r;
        const char* id_hex;
    };
    const std::array<Vec, 5> vectors{{
        {"124.31.75.21", 1, "5fbfbff10c5d6a4ec8a88e4c6ab4c28b95eee401"},
        {"21.75.31.124", 86, "5a3ce9c14e7a08645677bbd1cfe7d8f956d53256"},
        {"65.23.51.170", 22, "a5d43220bc8f112a3d426c84764f8c2a1150e616"},
        {"84.124.73.14", 65, "1b0321dd1bb1fe518101ceef99462b947a01ff41"},
        {"43.213.53.83", 90, "e56f6cbf5b7c4be0237986d5243b87aa6d51305a"},
    }};

    for (const auto& v : vectors) {
        const auto ip = harbour::IpAddress::Parse(v.ip);
        ASSERT_TRUE(ip.has_value());
        const auto expected_id = HexToNodeId(v.id_hex);
        EXPECT_TRUE(harbour::VerifyBep42NodeId(expected_id, *ip)) << v.ip;

        const auto gen = harbour::GenerateBep42NodeId(*ip, v.r);
        EXPECT_TRUE(harbour::VerifyBep42NodeId(gen, *ip)) << v.ip;
        EXPECT_EQ(gen[0], expected_id[0]);
        EXPECT_EQ(gen[1], expected_id[1]);
        EXPECT_EQ(std::to_integer<std::uint8_t>(gen[2]) & 0xF8U,
                  std::to_integer<std::uint8_t>(expected_id[2]) & 0xF8U);
        EXPECT_EQ(std::to_integer<std::uint8_t>(gen[19]), v.r);
    }

    auto v6_pub = harbour::IpAddress::Parse("2001:db8::1");
    ASSERT_TRUE(v6_pub.has_value());
    const auto v6_id = harbour::GenerateBep42NodeId(*v6_pub, 5U);
    EXPECT_TRUE(harbour::VerifyBep42NodeId(v6_id, *v6_pub));

    EXPECT_TRUE(harbour::IsLocalOrPrivateIp(harbour::IpAddress::LoopbackV4()));
    EXPECT_TRUE(harbour::IsLocalOrPrivateIp(*harbour::IpAddress::Parse("192.168.1.50")));
    EXPECT_FALSE(harbour::IsLocalOrPrivateIp(*harbour::IpAddress::Parse("124.31.75.21")));
}

TEST(DhtSecurityTest, EnforcesRoutingTableSubnetCapAndBep42EvictionPriority) {
    const auto self_ip = *harbour::IpAddress::Parse("84.124.73.14");
    const auto self_id = harbour::GenerateBep42NodeId(self_ip, 65U);
    harbour::RoutingTable rt(self_id);
    const auto now = std::chrono::steady_clock::now();

    // Flip top bit of self_id so all test nodes land in bucket 0.
    auto make_bucket0_id = [&](std::uint8_t tag) {
        harbour::NodeId id{};
        id[0] = static_cast<std::byte>(std::to_integer<std::uint8_t>(self_id[0]) ^ 0x80U);
        id[18] = static_cast<std::byte>(tag);
        return id;
    };

    // Fill bucket 0 with 8 non-BEP42 public contacts in distinct /24 subnets.
    for (int i = 1; i <= 8; ++i) {
        const auto ip = *harbour::IpAddress::Parse("44." + std::to_string(i) + ".1.10");
        auto id = make_bucket0_id(static_cast<std::uint8_t>(i));
        if (harbour::VerifyBep42NodeId(id, ip)) {
            id[0] ^= std::byte{0x01};
        }
        const auto res = rt.InsertOrUpdate(id, harbour::Endpoint{ip, 6881U}, now);
        EXPECT_EQ(res.outcome, harbour::RoutingTable::InsertOutcome::Inserted);
    }

    // Same /24 subnet as 44.1.1.10 is rejected.
    const auto same_subnet_ip = *harbour::IpAddress::Parse("44.1.1.99");
    const auto same_res =
        rt.InsertOrUpdate(make_bucket0_id(99U), harbour::Endpoint{same_subnet_ip, 6881U}, now);
    EXPECT_EQ(same_res.outcome, harbour::RoutingTable::InsertOutcome::Ignored);

    // A valid BEP-42 contact from a fresh /24 displaces an invalid BEP-42 contact.
    const auto good_ip = *harbour::IpAddress::Parse("91.10.20.30");
    auto good_id = harbour::GenerateBep42NodeId(good_ip, 3U);
    if ((std::to_integer<std::uint8_t>(good_id[0]) ^ std::to_integer<std::uint8_t>(self_id[0])) <
        0x80U) {
        // Pick another IP that lands in bucket 0 if needed.
        const auto good_ip2 = *harbour::IpAddress::Parse("124.31.75.21");
        good_id = HexToNodeId("5fbfbff10c5d6a4ec8a88e4c6ab4c28b95eee401");
        if (((std::to_integer<std::uint8_t>(good_id[0]) ^
              std::to_integer<std::uint8_t>(self_id[0])) &
             0x80U) != 0U) {
            const auto disp = rt.InsertOrUpdate(good_id, harbour::Endpoint{good_ip2, 6881U}, now);
            EXPECT_EQ(disp.outcome, harbour::RoutingTable::InsertOutcome::Inserted);
        }
    } else {
        const auto disp = rt.InsertOrUpdate(good_id, harbour::Endpoint{good_ip, 6881U}, now);
        EXPECT_EQ(disp.outcome, harbour::RoutingTable::InsertOutcome::Inserted);
    }
    EXPECT_EQ(rt.Size(), 8U);
}

TEST(DhtSecurityTest, ExternalIpVoterRequiresQuorumAndBloomFilterEstimatesCounts) {
    harbour::ExternalIpVoter voter(3U);
    const auto obs = *harbour::IpAddress::Parse("198.51.100.7");
    EXPECT_FALSE(voter.RecordVote(*harbour::IpAddress::Parse("1.1.1.1"), obs).has_value());
    EXPECT_FALSE(voter.RecordVote(*harbour::IpAddress::Parse("1.1.1.1"), obs).has_value());
    EXPECT_FALSE(voter.RecordVote(*harbour::IpAddress::Parse("8.8.8.8"), obs).has_value());
    const auto reached = voter.RecordVote(*harbour::IpAddress::Parse("9.9.9.9"), obs);
    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(*reached, obs);

    harbour::DhtBloomFilter bf;
    for (int i = 1; i <= 40; ++i) {
        bf.Insert(*harbour::IpAddress::Parse("203.0.113." + std::to_string(i)));
    }
    const std::uint32_t est = bf.EstimateCount();
    EXPECT_GE(est, 32U);
    EXPECT_LE(est, 48U);
}

TEST(KrpcAndExtensionTest, RoundTripsBep42Bep33Bep43AndBep10Extensions) {
    const auto self_id = HexToNodeId("5fbfbff10c5d6a4ec8a88e4c6ab4c28b95eee401");
    const auto info_hash = HexToNodeId("1b0321dd1bb1fe518101ceef99462b947a01ff41");
    const auto query_pkt =
        harbour::KrpcCodec::BuildGetPeersQuery("tx1", self_id, info_hash, true, true, true, true);
    const auto q_parsed = harbour::KrpcCodec::Parse(query_pkt);
    ASSERT_TRUE(q_parsed.has_value());
    EXPECT_TRUE(q_parsed->scrape);
    EXPECT_TRUE(q_parsed->read_only);

    harbour::DhtBloomFilter sd;
    sd.Insert(*harbour::IpAddress::Parse("198.51.100.10"));
    harbour::DhtBloomFilter pe;
    pe.Insert(*harbour::IpAddress::Parse("198.51.100.20"));
    const harbour::Endpoint ext_ep{*harbour::IpAddress::Parse("203.0.113.5"), 51413U};

    const auto resp_pkt = harbour::KrpcCodec::BuildGetPeersResponse(
        "tx1", self_id, "tok", {}, {}, true, false, ext_ep, sd.Bytes(), pe.Bytes());
    const auto r_parsed = harbour::KrpcCodec::Parse(resp_pkt);
    ASSERT_TRUE(r_parsed.has_value());
    ASSERT_TRUE(r_parsed->external_ip.has_value());
    EXPECT_EQ(*r_parsed->external_ip, ext_ep.ip);
    ASSERT_TRUE(r_parsed->bf_seeders.has_value());
    ASSERT_TRUE(r_parsed->bf_peers.has_value());
    EXPECT_EQ(harbour::DhtBloomFilter(*r_parsed->bf_seeders).EstimateCount(), 1U);
    EXPECT_EQ(harbour::DhtBloomFilter(*r_parsed->bf_peers).EstimateCount(), 1U);

    const auto your_ip = *harbour::IpAddress::Parse("198.51.100.42");
    const auto ehs_bytes =
        harbour::EncodeExtendedHandshake(51413U, 0U, false, true, false, your_ip, 128U);
    const auto ehs = harbour::ParseExtendedHandshake(ehs_bytes);
    ASSERT_TRUE(ehs.has_value());
    ASSERT_TRUE(ehs->your_ip.has_value());
    EXPECT_EQ(*ehs->your_ip, your_ip);
    EXPECT_EQ(ehs->reqq, std::optional<std::uint32_t>(128U));
}

TEST(InflateAndHttpHardeningTest, DecodesGzipFixedDeflateAndRejectsCorruptOrOversized) {
    const std::string_view payload = "harbour-gzip-tracker-announce-payload";
    auto gz = MakeStoredGzip(payload);
    const auto unzipped = harbour::InflateGzip(gz);
    ASSERT_TRUE(unzipped.has_value()) << unzipped.error().message;
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(unzipped->data()), unzipped->size()),
              payload);

    // Output limit enforcement (zip-bomb protection)
    EXPECT_FALSE(harbour::InflateGzip(gz, 8U).has_value());

    // Corrupt CRC32 rejected
    gz[gz.size() - 5U] ^= std::byte{0xFF};
    EXPECT_FALSE(harbour::InflateGzip(gz).has_value());

    // Fixed Huffman raw deflate for "Hello"
    const std::array<std::byte, 7> fixed_hello{
        std::byte{0xF3}, std::byte{0x48}, std::byte{0xCD}, std::byte{0xC9},
        std::byte{0xC9}, std::byte{0x07}, std::byte{0x00}};
    const auto raw_res = harbour::InflateRaw(fixed_hello);
    ASSERT_TRUE(raw_res.has_value()) << raw_res.error().message;
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(raw_res->data()), raw_res->size()),
              "Hello");

    EXPECT_EQ(harbour::ParseRetryAfterSeconds(" 45 "), std::optional<std::uint32_t>(45U));
    EXPECT_FALSE(harbour::ParseRetryAfterSeconds("abc").has_value());
}

} // namespace
