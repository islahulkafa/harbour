#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "peer/mse_handshake.hpp"
#include "platform/endpoint.hpp"
#include "session/lsd_service.hpp"
#include "session/port_mapper.hpp"
#include "torrent/torrent_meta.hpp"

TEST(MseHandshakeTest, CompletesDiffieHellmanAndRc4StreamExchange) {
    harbour::InfoHash skey{};
    skey.fill(std::byte{0x3C});
    std::vector<harbour::InfoHash> active_hashes{skey};

    const std::string initial_msg = "hello-encrypted-peer";
    const auto init_bytes =
        std::as_bytes(std::span<const char>(initial_msg.data(), initial_msg.size()));

    harbour::MseInitiator initiator(skey, init_bytes);
    harbour::MseResponder responder(active_hashes);

    // 1. Initiator sends Ya || PadA
    const auto msg1 = initiator.Start();
    ASSERT_GE(msg1.size(), 96U);

    // 2. Responder consumes msg1 and emits Yb || PadB
    std::vector<std::byte> init_rx;
    std::vector<std::byte> resp_rx = msg1;
    std::vector<std::byte> resp_tx;
    auto st_r1 = responder.Advance(resp_rx, resp_tx);
    ASSERT_TRUE(st_r1.has_value()) << st_r1.error().ToString();
    EXPECT_EQ(*st_r1, harbour::MseState::NeedMoreData);
    ASSERT_GE(resp_tx.size(), 96U);

    // 3. Initiator consumes Yb || PadB and sends HASH('req1'||S)... + encrypted payload
    init_rx.insert(init_rx.end(), resp_tx.begin(), resp_tx.end());
    resp_tx.clear();
    std::vector<std::byte> init_tx;
    auto st_i1 = initiator.Advance(init_rx, init_tx);
    ASSERT_TRUE(st_i1.has_value()) << st_i1.error().ToString();
    EXPECT_EQ(*st_i1, harbour::MseState::NeedMoreData);
    ASSERT_FALSE(init_tx.empty());

    // 4. Responder authenticates SKEY, decrypts VC/IA, sends encrypted reply
    resp_rx.insert(resp_rx.end(), init_tx.begin(), init_tx.end());
    init_tx.clear();
    auto st_r2 = responder.Advance(resp_rx, resp_tx);
    ASSERT_TRUE(st_r2.has_value()) << st_r2.error().ToString();
    EXPECT_EQ(*st_r2, harbour::MseState::Established);
    EXPECT_EQ(responder.MatchedHash(), skey);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(responder.InitialPayload().data()),
                          responder.InitialPayload().size()),
              initial_msg);

    // 5. Initiator verifies responder's encrypted crypto_select reply
    init_rx.insert(init_rx.end(), resp_tx.begin(), resp_tx.end());
    resp_tx.clear();
    auto st_i2 = initiator.Advance(init_rx, init_tx);
    ASSERT_TRUE(st_i2.has_value()) << st_i2.error().ToString();
    EXPECT_EQ(*st_i2, harbour::MseState::Established);

    // 6. Verify derived RC4 ciphers decrypt bidirectionally
    auto i_ciphers = initiator.TakeCiphers();
    auto r_ciphers = responder.TakeCiphers();
    std::vector<std::byte> wire_msg(init_bytes.begin(), init_bytes.end());
    i_ciphers.first.ApplyInPlace(wire_msg);
    EXPECT_NE(std::vector<std::byte>(init_bytes.begin(), init_bytes.end()), wire_msg);
    r_ciphers.second.ApplyInPlace(wire_msg);
    EXPECT_EQ(wire_msg, std::vector<std::byte>(init_bytes.begin(), init_bytes.end()));
}

TEST(LsdServiceTest, BuildsAndParsesBep14MulticastPackets) {
    harbour::InfoHash h1{};
    h1.fill(std::byte{0xAB});
    const auto pkt = harbour::LsdService::BuildAnnouncePacket(51413, {&h1, 1}, "cookie123");

    const auto self_ip = harbour::IpAddress(harbour::IpAddress::V4Bytes{192, 168, 1, 50});
    // Self-cookie must be ignored
    const auto ignored = harbour::LsdService::ParseAnnouncePacket(pkt, self_ip, "cookie123");
    EXPECT_TRUE(ignored.empty());

    // Different cookie yields endpoint + info_hash
    const auto parsed = harbour::LsdService::ParseAnnouncePacket(pkt, self_ip, "other_cookie");
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].first, h1);
    EXPECT_EQ(parsed[0].second.ToString(), "192.168.1.50:51413");

    const auto pkt6 = harbour::LsdService::BuildAnnouncePacket(51413, {&h1, 1}, "cookie123", true);
    const std::string_view pkt6_sv(reinterpret_cast<const char*>(pkt6.data()), pkt6.size());
    EXPECT_NE(pkt6_sv.find("Host: [ff15::efc0:988f]:6771\r\n"), std::string_view::npos);
    const auto parsed6 = harbour::LsdService::ParseAnnouncePacket(
        pkt6, *harbour::IpAddress::Parse("fe80::1"), "other_cookie");
    ASSERT_EQ(parsed6.size(), 1U);
    EXPECT_EQ(parsed6[0].second.ToString(), "[fe80::1]:51413");
}

TEST(PortMapperTest, EncodesAndDecodesNatPmpPackets) {
    const auto req = harbour::PortMapper::BuildNatPmpMapRequest(51413, 51413, 3600, true);
    ASSERT_EQ(req.size(), 12U);
    EXPECT_EQ(req[0], std::byte{0}); // version 0
    EXPECT_EQ(req[1], std::byte{2}); // opcode 2 = TCP

    const std::array<std::byte, 16> resp{
        std::byte{0},    std::byte{130},  std::byte{0},    std::byte{0},
        std::byte{0},    std::byte{0},    std::byte{0},    std::byte{10},
        std::byte{0xC8}, std::byte{0xD5},                                  // 51413
        std::byte{0xC8}, std::byte{0xD5},                                  // 51413
        std::byte{0},    std::byte{0},    std::byte{0x0E}, std::byte{0x10} // 3600
    };
    const auto parsed = harbour::PortMapper::ParseNatPmpMapResponse(resp);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->internal_port, 51413U);
    EXPECT_EQ(parsed->external_port, 51413U);
    EXPECT_EQ(parsed->lifetime_sec, 3600U);
}
