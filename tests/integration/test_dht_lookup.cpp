#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <thread>
#include <vector>

#include "dht/dht_node.hpp"
#include "platform/poller.hpp"
#include "torrent/torrent_meta.hpp"

TEST(DhtLookupIntegrationTest, AnnouncesAndResolvesPeersAcrossLocalDhtSwarm) {
    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    std::vector<std::unique_ptr<harbour::DhtNode>> nodes;
    for (int i = 0; i < 4; ++i) {
        auto node = harbour::DhtNode::Create(
            harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0},
            {}
        );
        ASSERT_TRUE(node.has_value());
        ASSERT_TRUE(poller->Add((*node)->NativeHandle(), harbour::PollEvents::Read).has_value());
        nodes.push_back(std::move(*node));
    }

    // Wire mesh: 0 <-> 1 <-> 2 <-> 3
    for (std::size_t i = 0; i + 1U < nodes.size(); ++i) {
        nodes[i]->Ping(nodes[i + 1U]->LocalEndpoint());
        nodes[i + 1U]->Ping(nodes[i]->LocalEndpoint());
    }

    auto pump = [&](std::chrono::milliseconds dur) {
        const auto until = std::chrono::steady_clock::now() + dur;
        while (std::chrono::steady_clock::now() < until) {
            auto ready = poller->Poll(std::chrono::milliseconds(10));
            if (ready.has_value()) {
                for (const auto& ev : *ready) {
                    for (auto& n : nodes) {
                        if (n->NativeHandle() == ev.handle) {
                            n->OnReadable();
                        }
                    }
                }
            }
            for (auto& n : nodes) {
                n->OnTick(std::chrono::steady_clock::now());
            }
        }
    };

    pump(std::chrono::milliseconds(200));
    EXPECT_GE(nodes[0]->RoutingTableSize(), 1U);

    harbour::InfoHash target_hash{};
    target_hash.fill(std::byte{0x7A});

    // Node 3 announces itself on port 55555
    nodes[3]->StartGetPeersLookup(target_hash, 55555, true);
    pump(std::chrono::milliseconds(400));

    // Node 0 looks up peers for target_hash
    std::vector<harbour::Endpoint> discovered;
    nodes[0]->StartGetPeersLookup(
        target_hash,
        0,
        false,
        [&](const harbour::InfoHash&, std::span<const harbour::Endpoint> eps) {
            discovered.insert(discovered.end(), eps.begin(), eps.end());
        }
    );
    pump(std::chrono::milliseconds(500));

    bool found_55555 = false;
    for (const auto& ep : discovered) {
        if (ep.port == 55555U) {
            found_55555 = true;
            break;
        }
    }
    EXPECT_TRUE(found_55555);
}
