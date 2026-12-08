#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "peer/peer_codec.hpp"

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
    const auto half = harbour::TryDecodeHandshake(std::span<const std::byte>(encoded).subspan(0, 30), parsed);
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
        3,
        0,
        std::vector<std::byte>{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}}
    }));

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
    const std::array<std::byte, 8> oversized{
        std::byte{0x01}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x07}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}
    };
    std::size_t consumed = 0;
    EXPECT_FALSE(harbour::TryDecodeWireMessage(oversized, consumed).has_value());

    const std::array<std::byte, 1> valid_bf{std::byte{0x80}};
    EXPECT_TRUE(harbour::ValidateBitfield(valid_bf, 1));
    const std::array<std::byte, 1> dirty_spare_bf{std::byte{0x81}};
    EXPECT_FALSE(harbour::ValidateBitfield(dirty_spare_bf, 1));
    EXPECT_FALSE(harbour::ValidateBitfield(valid_bf, 9));
}
