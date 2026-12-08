#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <vector>

#include "net/utp_codec.hpp"
#include "net/utp_manager.hpp"

namespace harbour {
namespace {

TEST(UtpCodecTest, RoundTripsHeaderAndSack) {
    UtpHeader h;
    h.type = UtpPacketType::Data;
    h.connection_id = 0x1234U;
    h.timestamp_us = 0xAABBCCDDU;
    h.timestamp_diff_us = 42000U;
    h.wnd_size = 262144U;
    h.seq_nr = 77U;
    h.ack_nr = 15U;

    const std::array<std::uint8_t, 4> sack{0x05U, 0x00U, 0x80U, 0x01U};
    const std::array<std::byte, 5> payload{
        std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'}, std::byte{'o'}
    };
    const auto wire = EncodeUtpPacket(h, sack, payload);
    EXPECT_TRUE(IsLikelyUtpPacket(wire));
    EXPECT_EQ(wire.size(), kUtpHeaderSize + 6U + 5U);

    auto decoded = DecodeUtpPacket(wire);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->header.type, UtpPacketType::Data);
    EXPECT_EQ(decoded->header.connection_id, 0x1234U);
    EXPECT_EQ(decoded->header.timestamp_us, 0xAABBCCDDU);
    EXPECT_EQ(decoded->header.timestamp_diff_us, 42000U);
    EXPECT_EQ(decoded->header.wnd_size, 262144U);
    EXPECT_EQ(decoded->header.seq_nr, 77U);
    EXPECT_EQ(decoded->header.ack_nr, 15U);
    ASSERT_EQ(decoded->sack_bitmask.size(), 4U);
    EXPECT_EQ(decoded->sack_bitmask[0], 0x05U);
    EXPECT_EQ(decoded->payload.size(), 5U);
}

TEST(LedbatTest, GrowsOnLowDelayAndShrinksOnHighQueueingDelay) {
    LedbatController ledbat;
    const std::uint32_t initial = ledbat.CwndBytes();
    std::uint64_t now_us = 1'000'000ULL;

    // Baseline 10ms one-way delay -> queueing delay = 0ms -> cwnd grows
    for (int i = 0; i < 10; ++i) {
        ledbat.OnBytesAcked(kUtpMaxPayload, 10'000U, now_us);
        now_us += 20'000ULL;
    }
    const std::uint32_t grown = ledbat.CwndBytes();
    EXPECT_GT(grown, initial);

    // 250ms delay -> queueing delay = 240ms > 100ms target -> cwnd shrinks
    for (int i = 0; i < 10; ++i) {
        ledbat.OnBytesAcked(kUtpMaxPayload, 250'000U, now_us);
        now_us += 20'000ULL;
    }
    EXPECT_LT(ledbat.CwndBytes(), grown);

    const std::uint32_t before_loss = ledbat.CwndBytes();
    ledbat.OnPacketLoss();
    EXPECT_LE(ledbat.CwndBytes(), before_loss);
}

TEST(UtpManagerTest, TransfersMultiChunkStreamWithSimulatedPacketLoss) {
    struct QueuedPkt {
        std::vector<std::byte> bytes;
        Endpoint from;
    };
    const Endpoint ep_a{IpAddress::LoopbackV4(), 40001};
    const Endpoint ep_b{IpAddress::LoopbackV4(), 40002};

    std::deque<QueuedPkt> to_a;
    std::deque<QueuedPkt> to_b;
    std::size_t packets_to_b = 0;
    bool dropped_once = false;

    UtpManager mgr_a([&](std::span<const std::byte> data, const Endpoint&) {
        ++packets_to_b;
        if (!dropped_once && packets_to_b == 4U) {
            dropped_once = true;
            return true;
        }
        to_b.emplace_back(std::vector<std::byte>(data.begin(), data.end()), ep_a);
        return true;
    });
    UtpManager mgr_b([&](std::span<const std::byte> data, const Endpoint&) {
        to_a.emplace_back(std::vector<std::byte>(data.begin(), data.end()), ep_b);
        return true;
    });

    const UtpStreamId sid_a = mgr_a.Connect(ep_b);

    auto pump_network = [&](std::chrono::steady_clock::time_point now) {
        while (!to_a.empty() || !to_b.empty()) {
            while (!to_b.empty()) {
                auto p = std::move(to_b.front());
                to_b.pop_front();
                mgr_b.HandleDatagram(p.bytes, p.from);
            }
            while (!to_a.empty()) {
                auto p = std::move(to_a.front());
                to_a.pop_front();
                mgr_a.HandleDatagram(p.bytes, p.from);
            }
        }
        mgr_a.Tick(now);
        mgr_b.Tick(now);
    };

    auto t0 = std::chrono::steady_clock::now();
    pump_network(t0);
    EXPECT_EQ(mgr_a.State(sid_a), UtpStreamState::Connected);
    const auto accepted = mgr_b.PopAccepted();
    ASSERT_EQ(accepted.size(), 1U);
    const UtpStreamId sid_b = accepted[0];

    std::vector<std::byte> payload(12000U);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>((i * 31U) & 0xFFU);
    }

    std::size_t sent = 0;
    std::vector<std::byte> received;
    for (int step = 0; step < 60 && received.size() < payload.size(); ++step) {
        if (sent < payload.size()) {
            auto sr = mgr_a.Send(sid_a, std::span<const std::byte>(payload).subspan(sent));
            if (sr.has_value()) {
                sent += sr->bytes;
            }
        }
        t0 += std::chrono::milliseconds(60);
        pump_network(t0);
        std::array<std::byte, 4096> rx_tmp{};
        while (true) {
            auto rr = mgr_b.Recv(sid_b, rx_tmp);
            if (!rr || rr->bytes == 0U) {
                break;
            }
            received.insert(
                received.end(),
                rx_tmp.begin(),
                rx_tmp.begin() + static_cast<std::ptrdiff_t>(rr->bytes)
            );
        }
    }

    EXPECT_TRUE(dropped_once);
    EXPECT_EQ(received, payload);

    mgr_a.Close(sid_a);
    for (int step = 0; step < 10; ++step) {
        t0 += std::chrono::milliseconds(50);
        pump_network(t0);
    }
    std::array<std::byte, 64> eof_buf{};
    auto fin_read = mgr_b.Recv(sid_b, eof_buf);
    ASSERT_TRUE(fin_read.has_value());
    EXPECT_TRUE(fin_read->closed);
}

} // namespace
} // namespace harbour
