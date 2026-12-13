#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "peer/extension_protocol.hpp"
#include "peer/peer_codec.hpp"
#include "peer/peer_connection.hpp"
#include "peer/peer_priority.hpp"
#include "peer/tcp_transport.hpp"

TEST(PeerCodecTest, RoundTripsHandshakeAndReservedBits) {
    harbour::PeerHandshake hs;
    hs.reserved[5] = std::byte{0x10}; // BEP 10 Extension Protocol
    hs.reserved[7] = std::byte{0x01}; // BEP 5 DHT
    hs.info_hash.fill(std::byte{0xAB});
    hs.peer_id.fill(std::byte{0xCD});

    const auto encoded = harbour::EncodeHandshake(hs);
    EXPECT_EQ(encoded.size(), 68U);
    EXPECT_EQ(encoded[0], std::byte{19});

    harbour::PeerHandshake parsed;
    const auto half =
        harbour::TryDecodeHandshake(std::span<const std::byte>(encoded).subspan(0, 30), parsed);
    ASSERT_TRUE(half.has_value());
    EXPECT_FALSE(*half);

    const auto full = harbour::TryDecodeHandshake(encoded, parsed);
    ASSERT_TRUE(full.has_value());
    EXPECT_TRUE(*full);
    EXPECT_EQ(parsed.info_hash, hs.info_hash);
    EXPECT_EQ(parsed.peer_id, hs.peer_id);
    EXPECT_TRUE(parsed.SupportsExtensions());
    EXPECT_TRUE(parsed.SupportsDht());

    auto bad = encoded;
    bad[1] = std::byte{'X'};
    EXPECT_FALSE(harbour::TryDecodeHandshake(bad, parsed).has_value());
}

TEST(PeerCodecTest, DecodesFragmentedAndCoalescedWireFrames) {
    std::vector<std::byte> stream;
    auto append = [&stream](const std::vector<std::byte>& v) {
        stream.insert(stream.end(), v.begin(), v.end());
    };

    append(harbour::EncodeWireMessage(harbour::WireKeepAlive{}));
    append(harbour::EncodeWireMessage(harbour::WireUnchoke{}));
    append(harbour::EncodeWireMessage(harbour::WireHave{42}));
    append(harbour::EncodeWireMessage(harbour::WireRequest{3, 16384, 16384}));
    append(harbour::EncodeWireMessage(harbour::WirePiece{
        3, 0, std::vector<std::byte>{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}}}));

    // Feed 1 byte at a time into an accumulator and verify exact 5 messages decode
    std::vector<std::byte> rx_buf;
    std::vector<harbour::WireMessage> decoded;
    for (std::byte b : stream) {
        rx_buf.push_back(b);
        while (true) {
            std::size_t consumed = 0;
            auto msg = harbour::TryDecodeWireMessage(rx_buf, consumed);
            ASSERT_TRUE(msg.has_value());
            if (!msg->has_value()) {
                break;
            }
            decoded.push_back(std::move(**msg));
            rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(consumed));
        }
    }

    EXPECT_TRUE(rx_buf.empty());
    ASSERT_EQ(decoded.size(), 5U);
    EXPECT_TRUE(std::holds_alternative<harbour::WireKeepAlive>(decoded[0]));
    EXPECT_TRUE(std::holds_alternative<harbour::WireUnchoke>(decoded[1]));
    ASSERT_TRUE(std::holds_alternative<harbour::WireHave>(decoded[2]));
    EXPECT_EQ(std::get<harbour::WireHave>(decoded[2]).piece_index, 42U);
    ASSERT_TRUE(std::holds_alternative<harbour::WireRequest>(decoded[3]));
    EXPECT_EQ(std::get<harbour::WireRequest>(decoded[3]).begin, 16384U);
    ASSERT_TRUE(std::holds_alternative<harbour::WirePiece>(decoded[4]));
    EXPECT_EQ(std::get<harbour::WirePiece>(decoded[4]).block.size(), 4U);
}

TEST(PeerCodecTest, RejectsOversizedFrameAndInvalidBitfieldSpareBits) {
    const std::array<std::byte, 8> oversized{std::byte{0x01}, std::byte{0x00}, std::byte{0x00},
                                             std::byte{0x00}, std::byte{0x07}, std::byte{0x00},
                                             std::byte{0x00}, std::byte{0x00}};
    std::size_t consumed = 0;
    EXPECT_FALSE(harbour::TryDecodeWireMessage(oversized, consumed).has_value());

    const std::array<std::byte, 1> valid_bf{std::byte{0x80}};
    EXPECT_TRUE(harbour::ValidateBitfield(valid_bf, 1));
    const std::array<std::byte, 1> dirty_spare_bf{std::byte{0x81}};
    EXPECT_FALSE(harbour::ValidateBitfield(dirty_spare_bf, 1));
    EXPECT_FALSE(harbour::ValidateBitfield(valid_bf, 9));
}

TEST(PeerConnectionTest, AdaptivePipelineScalesWithRateAndClampsWhenSnubbed) {
    auto sock = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(sock.has_value());
    harbour::PeerConnection peer(
        1,
        std::make_unique<harbour::TcpTransport>(
            std::move(*sock), harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 6881}, false),
        false);
    EXPECT_EQ(peer.DesiredPipelineDepth(), 16U);

    // ~2 MiB/s -> 1.5s * 2 MiB/s / 16 KiB = 192 blocks
    peer.RecordDownloadBytes(2ULL * 1024ULL * 1024ULL);
    peer.TickRates(1.0);
    peer.RecordDownloadBytes(2ULL * 1024ULL * 1024ULL);
    peer.TickRates(1.0);
    EXPECT_GT(peer.DesiredPipelineDepth(), 64U);
    EXPECT_LE(peer.DesiredPipelineDepth(), 256U);

    peer.snubbed = true;
    EXPECT_EQ(peer.DesiredPipelineDepth(), 4U);
}

TEST(MetadataFetcherTest, RecoversFromRejectAndStaleTimeout) {
    harbour::InfoHash dummy{};
    harbour::MetadataFetcher fetcher(dummy);
    fetcher.SetTotalSize(32768U); // 2 pieces

    const auto now = std::chrono::steady_clock::now();
    const auto p1_reqs = fetcher.PickRequests(101, 2, now);
    ASSERT_EQ(p1_reqs.size(), 2U);

    fetcher.OnPieceReject(p1_reqs[0], 101);
    const auto p2_reqs = fetcher.PickRequests(102, 2, now);
    ASSERT_EQ(p2_reqs.size(), 1U);
    EXPECT_EQ(p2_reqs[0], p1_reqs[0]);

    fetcher.ExpireStaleRequests(now + std::chrono::seconds(11), std::chrono::seconds(10));
    const auto p3_reqs = fetcher.PickRequests(103, 2, now + std::chrono::seconds(11));
    EXPECT_FALSE(p3_reqs.empty());
}

TEST(PexCodecTest, RoundTripsIpv6Added6AndDropped6) {
    const auto ip6_a = harbour::IpAddress::Parse("2001:db8::10");
    const auto ip6_b = harbour::IpAddress::Parse("2001:db8::20");
    ASSERT_TRUE(ip6_a.has_value() && ip6_b.has_value());

    harbour::PexState pex;
    const std::vector<harbour::Endpoint> cur1{
        harbour::Endpoint{*ip6_a, 51413},
        harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 51414}};
    const auto msg1 = pex.BuildDeltaMessage(cur1);
    ASSERT_TRUE(msg1.has_value());
    const auto parsed1 = harbour::ParsePexMessage(*msg1);
    ASSERT_TRUE(parsed1.has_value());
    EXPECT_EQ(parsed1->added.size(), 2U);

    const std::vector<harbour::Endpoint> cur2{harbour::Endpoint{*ip6_b, 51415}};
    const auto msg2 = pex.BuildDeltaMessage(cur2);
    ASSERT_TRUE(msg2.has_value());
    const auto parsed2 = harbour::ParsePexMessage(*msg2);
    ASSERT_TRUE(parsed2.has_value());
    ASSERT_EQ(parsed2->added.size(), 1U);
    EXPECT_TRUE(parsed2->added[0].ip.IsV6());
    EXPECT_EQ(parsed2->dropped.size(), 2U);
}

TEST(PeerWireTest, RoundTripsBep6FastExtensionMessagesAndAllowedFastSet) {
    harbour::PeerHandshake hs{};
    hs.SetSupportsFast(true);
    EXPECT_TRUE(hs.SupportsFast());

    const std::vector<harbour::WireMessage> msgs{
        harbour::WireSuggestPiece{12U},
        harbour::WireHaveAll{},
        harbour::WireHaveNone{},
        harbour::WireRejectRequest{3U, 16384U, 16384U},
        harbour::WireAllowedFast{99U},
    };
    for (const auto& m : msgs) {
        const auto wire = harbour::EncodeWireMessage(m);
        std::size_t consumed = 0U;
        const auto decoded = harbour::TryDecodeWireMessage(wire, consumed);
        ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
        ASSERT_TRUE(decoded->has_value());
        EXPECT_EQ(consumed, wire.size());
        EXPECT_EQ((*decoded)->index(), m.index());
    }

    // BEP 6 specification test vector: IP 80.4.4.200, info_hash = 0xaa * 20, num_pieces = 1313
    const auto ip = harbour::IpAddress::Parse("80.4.4.200");
    ASSERT_TRUE(ip.has_value());
    harbour::InfoHash ih{};
    ih.fill(std::byte{0xAA});
    const auto set = harbour::GenerateAllowedFastSet(*ip, ih, 1313U, 7U);
    const std::vector<std::uint32_t> expected{1059U, 431U, 808U, 1217U, 287U, 376U, 1188U};
    EXPECT_EQ(set, expected);
}

TEST(PeerPriorityTest, ComputesCrc32cAndBep40CanonicalPriority) {
    const std::string check = "123456789";
    EXPECT_EQ(harbour::Crc32c(std::as_bytes(std::span(check))), 0xE3069283U);

    const auto a = harbour::Endpoint{harbour::IpAddress::Parse("192.0.2.10").value(), 51413};
    const auto b = harbour::Endpoint{harbour::IpAddress::Parse("198.51.100.20").value(), 6881};
    EXPECT_EQ(harbour::ComputePeerPriority(a, b), harbour::ComputePeerPriority(b, a));

    // Same IP falls back to sorted ports
    const auto same1 = harbour::Endpoint{harbour::IpAddress::Parse("192.0.2.10").value(), 51413};
    const auto same2 = harbour::Endpoint{harbour::IpAddress::Parse("192.0.2.10").value(), 6881};
    EXPECT_EQ(harbour::ComputePeerPriority(same1, same2),
              harbour::ComputePeerPriority(same2, same1));
    EXPECT_NE(harbour::ComputePeerPriority(same1, same2), 0U);

    // IPv6 symmetry
    const auto v6_a = harbour::Endpoint{harbour::IpAddress::Parse("2001:db8::1").value(), 51413};
    const auto v6_b = harbour::Endpoint{harbour::IpAddress::Parse("2001:db8::2").value(), 6881};
    EXPECT_EQ(harbour::ComputePeerPriority(v6_a, v6_b), harbour::ComputePeerPriority(v6_b, v6_a));
}
