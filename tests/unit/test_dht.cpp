#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <vector>

#include "dht/krpc_codec.hpp"
#include "dht/routing_table.hpp"

TEST(DhtRoutingTableTest, OrdersByXorDistanceAndEnforcesBucketCapWithPingBeforeEvict) {
    harbour::NodeId self{};
    self.fill(std::byte{0x00});
    harbour::RoutingTable table(self);

    const auto now = std::chrono::steady_clock::now();
    // Insert 8 contacts in furthest bucket (MSB = 0x80)
    for (std::uint8_t i = 0; i < 8U; ++i) {
        harbour::NodeId id{};
        id[0] = std::byte{0x80};
        id[19] = static_cast<std::byte>(i + 1U);
        const auto ep = harbour::Endpoint{
            harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, static_cast<std::uint8_t>(i + 1U)}),
            6881
        };
        const auto res = table.InsertOrUpdate(id, ep, now);
        EXPECT_EQ(res.outcome, harbour::RoutingTable::InsertOutcome::Inserted);
    }

    // Make contact 0 questionable (>15 min old), then attempt to insert 9th in same bucket
    harbour::NodeId ninth{};
    ninth[0] = std::byte{0x80};
    ninth[19] = std::byte{99};
    const auto ep9 = harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, 99}), 6881};
    const auto res_full = table.InsertOrUpdate(ninth, ep9, now);
    // All 8 are fresh -> Ignored (bucket full of good nodes)
    EXPECT_EQ(res_full.outcome, harbour::RoutingTable::InsertOutcome::Ignored);

    // Advance time > 16 min so existing nodes are questionable -> NeedPingEvict
    const auto later = now + std::chrono::minutes(16);
    const auto res_evict = table.InsertOrUpdate(ninth, ep9, later);
    EXPECT_EQ(res_evict.outcome, harbour::RoutingTable::InsertOutcome::NeedPingEvict);
    ASSERT_TRUE(res_evict.evict_candidate.has_value());

    // Distance ordering check
    harbour::NodeId target{};
    target[0] = std::byte{0x80};
    target[19] = std::byte{0x03};
    const auto closest = table.FindClosest(target, 3);
    ASSERT_EQ(closest.size(), 3U);
    EXPECT_EQ(closest[0].id[19], std::byte{0x03});
}

TEST(DhtKrpcCodecTest, RoundTripsQueriesAndCompactNodeResponses) {
    harbour::NodeId self{};
    self.fill(std::byte{0x11});
    harbour::NodeId target{};
    target.fill(std::byte{0x22});

    const auto q = harbour::KrpcCodec::BuildGetPeersQuery("t1", self, target);
    const auto parsed_q = harbour::KrpcCodec::Parse(q);
    ASSERT_TRUE(parsed_q.has_value());
    EXPECT_EQ(parsed_q->type, harbour::KrpcType::Query);
    EXPECT_EQ(parsed_q->method, "get_peers");
    EXPECT_EQ(parsed_q->transaction_id, "t1");
    EXPECT_EQ(parsed_q->sender_id, self);
    EXPECT_EQ(parsed_q->target_or_info_hash, target);

    std::vector<harbour::DhtNodeInfo> nodes{
        {target, harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{127, 0, 0, 1}), 6881}}
    };
    const auto r = harbour::KrpcCodec::BuildGetPeersResponse("t1", self, "tok", {}, nodes);
    const auto parsed_r = harbour::KrpcCodec::Parse(r);
    ASSERT_TRUE(parsed_r.has_value());
    EXPECT_EQ(parsed_r->type, harbour::KrpcType::Response);
    EXPECT_EQ(parsed_r->token, "tok");
    ASSERT_EQ(parsed_r->nodes.size(), 1U);
    EXPECT_EQ(parsed_r->nodes[0].id, target);
    EXPECT_EQ(parsed_r->nodes[0].ep.port, 6881U);
}
