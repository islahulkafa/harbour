#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <vector>

#include "dht/dht_node.hpp"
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
        const auto ep = harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{
                                              10, 0, 0, static_cast<std::uint8_t>(i + 1U)}),
                                          6881};
        const auto res = table.InsertOrUpdate(id, ep, now);
        EXPECT_EQ(res.outcome, harbour::RoutingTable::InsertOutcome::Inserted);
    }

    // Make contact 0 questionable (>15 min old), then attempt to insert 9th in same bucket
    harbour::NodeId ninth{};
    ninth[0] = std::byte{0x80};
    ninth[19] = std::byte{99};
    const auto ep9 =
        harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, 99}), 6881};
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
        {target,
         harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{127, 0, 0, 1}), 6881}}};
    const auto r = harbour::KrpcCodec::BuildGetPeersResponse("t1", self, "tok", {}, nodes);
    const auto parsed_r = harbour::KrpcCodec::Parse(r);
    ASSERT_TRUE(parsed_r.has_value());
    EXPECT_EQ(parsed_r->type, harbour::KrpcType::Response);
    EXPECT_EQ(parsed_r->token, "tok");
    ASSERT_EQ(parsed_r->nodes.size(), 1U);
    EXPECT_EQ(parsed_r->nodes[0].id, target);
    EXPECT_EQ(parsed_r->nodes[0].ep.port, 6881U);
}

TEST(DhtStatePersistenceTest, RoundTripsSelfIdAndContactsAndRejectsCorruptData) {
    harbour::NodeId self{};
    self.fill(std::byte{0x42});
    auto node = harbour::DhtNode::CreateShared(
        harbour::Endpoint{harbour::IpAddress::AnyV4(), 6881},
        [](std::span<const std::byte>, const harbour::Endpoint&) { return true; },
        [](const harbour::InfoHash&, std::span<const harbour::Endpoint>) {}, self);

    harbour::NodeId c1{};
    c1[0] = std::byte{0x81};
    c1[19] = std::byte{0x01};
    harbour::NodeId c2{};
    c2[0] = std::byte{0x40};
    c2[19] = std::byte{0x02};
    const std::vector<harbour::DhtNodeInfo> seeds{
        {c1,
         harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{192, 0, 2, 10}), 6881}},
        {c2,
         harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{192, 0, 2, 20}), 6882}}};
    node->LoadSeedNodes(seeds);
    EXPECT_EQ(node->RoutingTableSize(), 2U);

    const auto encoded = node->EncodeState();
    auto decoded = harbour::DhtNode::DecodeState(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->self_id, self);
    ASSERT_EQ(decoded->nodes.size(), 2U);

    const std::array<std::byte, 4> corrupt{std::byte{'x'}, std::byte{'y'}, std::byte{'z'},
                                           std::byte{'!'}};
    EXPECT_FALSE(harbour::DhtNode::DecodeState(corrupt).has_value());
}

TEST(DhtLookupRecoveryTest, AdvancesToNextCandidateAfterQueryTimeout) {
    struct SentPkt {
        harbour::Endpoint to;
        std::vector<std::byte> bytes;
    };
    std::vector<SentPkt> sent;

    harbour::NodeId self{};
    self.fill(std::byte{0x01});
    auto node = harbour::DhtNode::CreateShared(
        harbour::Endpoint{harbour::IpAddress::AnyV4(), 6881},
        [&sent](std::span<const std::byte> data, const harbour::Endpoint& to) {
            sent.push_back(SentPkt{to, std::vector<std::byte>(data.begin(), data.end())});
            return true;
        },
        [](const harbour::InfoHash&, std::span<const harbour::Endpoint>) {}, self);

    // Seed 5 candidates (alpha=3 sends to first 3; remaining 2 wait until timeout recovery).
    std::vector<harbour::DhtNodeInfo> seeds;
    for (std::uint8_t i = 1; i <= 5; ++i) {
        harbour::NodeId cid{};
        cid[0] = std::byte{0x80};
        cid[19] = std::byte{i};
        seeds.push_back(
            {cid, harbour::Endpoint{harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, i}),
                                    6881}});
    }
    node->LoadSeedNodes(seeds);

    harbour::InfoHash target{};
    target[0] = std::byte{0x80};
    node->StartGetPeersLookup(target, 0, false);
    ASSERT_EQ(sent.size(), 3U);

    // Advance past 4s query timeout; OnTick should expire first 3 queries and advance lookup to
    // remaining 2.
    const auto future = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    node->OnTick(future);
    EXPECT_GE(sent.size(), 5U);
}

TEST(DhtKrpcCodecTest, RoundTripsIpv6Nodes6AndValues) {
    harbour::NodeId self{};
    self.fill(std::byte{0x11});
    harbour::NodeId n6_id{};
    n6_id.fill(std::byte{0x33});

    const auto v6_ip = harbour::IpAddress::Parse("2001:db8::1");
    ASSERT_TRUE(v6_ip.has_value());
    const std::vector<harbour::Endpoint> peers{harbour::Endpoint{*v6_ip, 6881}};
    const std::vector<harbour::DhtNodeInfo> nodes{{n6_id, harbour::Endpoint{*v6_ip, 6882}}};

    const auto r = harbour::KrpcCodec::BuildGetPeersResponse("t6", self, "tok6", peers, nodes);
    const auto parsed = harbour::KrpcCodec::Parse(r);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->peers.size(), 1U);
    EXPECT_TRUE(parsed->peers[0].ip.IsV6());
    EXPECT_EQ(parsed->peers[0].port, 6881U);
    ASSERT_EQ(parsed->nodes.size(), 1U);
    EXPECT_TRUE(parsed->nodes[0].ep.ip.IsV6());
    EXPECT_EQ(parsed->nodes[0].ep.port, 6882U);
}

TEST(DhtBep32Test, IsolatesFamiliesAndHonorsWantWithSiblingNode) {
    harbour::NodeId id4{};
    id4.fill(std::byte{0x11});
    harbour::NodeId id6 = id4;

    std::vector<std::vector<std::byte>> sent_v4;
    std::vector<std::vector<std::byte>> sent_v6;

    auto node4 = harbour::DhtNode::CreateShared(
        harbour::Endpoint{harbour::IpAddress::AnyV4(), 6881},
        [&](std::span<const std::byte> pkt, const harbour::Endpoint&) {
            sent_v4.emplace_back(pkt.begin(), pkt.end());
            return true;
        },
        {}, id4);
    auto node6 = harbour::DhtNode::CreateShared(
        harbour::Endpoint{harbour::IpAddress::AnyV6(), 6881},
        [&](std::span<const std::byte> pkt, const harbour::Endpoint&) {
            sent_v6.emplace_back(pkt.begin(), pkt.end());
            return true;
        },
        {}, id6);
    node4->SetSiblingNode(node6.get());
    node6->SetSiblingNode(node4.get());

    harbour::NodeId seed4_id{};
    seed4_id.fill(std::byte{0x22});
    harbour::NodeId seed6_id{};
    seed6_id.fill(std::byte{0x33});
    const harbour::Endpoint ep4{harbour::IpAddress(harbour::IpAddress::V4Bytes{10, 0, 0, 5}), 6881};
    const harbour::Endpoint ep6{*harbour::IpAddress::Parse("2001:db8::5"), 6881};

    // Cross-family seeds must be ignored by each routing table
    const std::array<harbour::DhtNodeInfo, 2> mixed_seeds{harbour::DhtNodeInfo{seed4_id, ep4},
                                                          harbour::DhtNodeInfo{seed6_id, ep6}};
    node4->LoadSeedNodes(mixed_seeds);
    node6->LoadSeedNodes(mixed_seeds);
    EXPECT_EQ(node4->RoutingTableSize(), 1U);
    EXPECT_EQ(node6->RoutingTableSize(), 1U);

    // Querying node4 with want=[n4, n6] must return both IPv4 and IPv6 nodes via sibling
    harbour::NodeId requester_id{};
    requester_id.fill(std::byte{0x44});
    const auto q_both =
        harbour::KrpcCodec::BuildFindNodeQuery("tx1", requester_id, id4, true, true);
    node4->HandleDatagram(q_both, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 7000});
    ASSERT_EQ(sent_v4.size(), 1U);
    auto r_both = harbour::KrpcCodec::Parse(sent_v4.back());
    ASSERT_TRUE(r_both.has_value());
    EXPECT_EQ(r_both->nodes.size(), 3U);
    bool has_seed4 = false;
    bool has_seed6 = false;
    for (const auto& n : r_both->nodes) {
        if (n.ep == ep4) {
            has_seed4 = true;
        } else if (n.ep == ep6) {
            has_seed6 = true;
        }
    }
    EXPECT_TRUE(has_seed4);
    EXPECT_TRUE(has_seed6);

    // Querying node4 with want=[n6] only must return only the IPv6 node
    const auto q_v6_only =
        harbour::KrpcCodec::BuildFindNodeQuery("tx2", requester_id, id4, false, true);
    node4->HandleDatagram(q_v6_only, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 7000});
    ASSERT_EQ(sent_v4.size(), 2U);
    auto r_v6_only = harbour::KrpcCodec::Parse(sent_v4.back());
    ASSERT_TRUE(r_v6_only.has_value());
    ASSERT_EQ(r_v6_only->nodes.size(), 1U);
    EXPECT_TRUE(r_v6_only->nodes[0].ep.ip.IsV6());
}
