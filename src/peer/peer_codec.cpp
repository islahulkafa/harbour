#include "peer/peer_codec.hpp"

#include <algorithm>
#include <cstring>

#include "crypto/sha1.hpp"
#include <string_view>

namespace harbour {

namespace {

constexpr std::string_view kProtocolStr = "BitTorrent protocol";

constexpr void WriteBe32(std::byte* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    p[1] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    p[2] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[3] = static_cast<std::byte>(v & 0xFFU);
}

constexpr void WriteBe16(std::byte* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[1] = static_cast<std::byte>(v & 0xFFU);
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[0])) << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[1])));
}

std::vector<std::byte> MakeSimpleMsg(std::uint8_t id) {
    std::vector<std::byte> out(5);
    WriteBe32(out.data(), 1U);
    out[4] = static_cast<std::byte>(id);
    return out;
}

} // namespace

std::array<std::byte, kHandshakeSize> EncodeHandshake(const PeerHandshake& hs) noexcept {
    std::array<std::byte, kHandshakeSize> out{};
    out[0] = std::byte{19};
    std::memcpy(out.data() + 1, kProtocolStr.data(), 19U);
    std::memcpy(out.data() + 20, hs.reserved.data(), 8U);
    std::memcpy(out.data() + 28, hs.info_hash.data(), 20U);
    std::memcpy(out.data() + 48, hs.peer_id.data(), 20U);
    return out;
}

Result<bool> TryDecodeHandshake(std::span<const std::byte> buffer, PeerHandshake& out) {
    if (buffer.empty()) {
        return false;
    }
    if (buffer[0] != std::byte{19}) {
        return MakeError(ErrorCode::ProtocolError, "Invalid BitTorrent handshake pstrlen");
    }
    if (buffer.size() < kHandshakeSize) {
        return false;
    }
    if (std::memcmp(buffer.data() + 1, kProtocolStr.data(), 19U) != 0) {
        return MakeError(ErrorCode::ProtocolError, "Invalid BitTorrent handshake protocol string");
    }
    std::memcpy(out.reserved.data(), buffer.data() + 20, 8U);
    std::memcpy(out.info_hash.data(), buffer.data() + 28, 20U);
    std::memcpy(out.peer_id.data(), buffer.data() + 48, 20U);
    return true;
}

std::vector<std::byte> EncodeWireMessage(const WireMessage& msg) {
    if (std::holds_alternative<WireKeepAlive>(msg)) {
        return std::vector<std::byte>(4, std::byte{0});
    }
    if (std::holds_alternative<WireChoke>(msg))
        return MakeSimpleMsg(0U);
    if (std::holds_alternative<WireUnchoke>(msg))
        return MakeSimpleMsg(1U);
    if (std::holds_alternative<WireInterested>(msg))
        return MakeSimpleMsg(2U);
    if (std::holds_alternative<WireNotInterested>(msg))
        return MakeSimpleMsg(3U);
    if (std::holds_alternative<WireHaveAll>(msg))
        return MakeSimpleMsg(14U);
    if (std::holds_alternative<WireHaveNone>(msg))
        return MakeSimpleMsg(15U);

    if (const auto* m = std::get_if<WireSuggestPiece>(&msg)) {
        std::vector<std::byte> out(9);
        WriteBe32(out.data(), 5U);
        out[4] = std::byte{13};
        WriteBe32(out.data() + 5, m->piece_index);
        return out;
    }
    if (const auto* m = std::get_if<WireRejectRequest>(&msg)) {
        std::vector<std::byte> out(17);
        WriteBe32(out.data(), 13U);
        out[4] = std::byte{16};
        WriteBe32(out.data() + 5, m->index);
        WriteBe32(out.data() + 9, m->begin);
        WriteBe32(out.data() + 13, m->length);
        return out;
    }
    if (const auto* m = std::get_if<WireAllowedFast>(&msg)) {
        std::vector<std::byte> out(9);
        WriteBe32(out.data(), 5U);
        out[4] = std::byte{17};
        WriteBe32(out.data() + 5, m->piece_index);
        return out;
    }

    if (const auto* m = std::get_if<WireHave>(&msg)) {
        std::vector<std::byte> out(9);
        WriteBe32(out.data(), 5U);
        out[4] = std::byte{4};
        WriteBe32(out.data() + 5, m->piece_index);
        return out;
    }
    if (const auto* m = std::get_if<WireBitfield>(&msg)) {
        std::vector<std::byte> out(5 + m->bitfield.size());
        WriteBe32(out.data(), static_cast<std::uint32_t>(1U + m->bitfield.size()));
        out[4] = std::byte{5};
        if (!m->bitfield.empty()) {
            std::memcpy(out.data() + 5, m->bitfield.data(), m->bitfield.size());
        }
        return out;
    }
    if (const auto* m = std::get_if<WireRequest>(&msg)) {
        std::vector<std::byte> out(17);
        WriteBe32(out.data(), 13U);
        out[4] = std::byte{6};
        WriteBe32(out.data() + 5, m->index);
        WriteBe32(out.data() + 9, m->begin);
        WriteBe32(out.data() + 13, m->length);
        return out;
    }
    if (const auto* m = std::get_if<WirePiece>(&msg)) {
        std::vector<std::byte> out(13 + m->block.size());
        WriteBe32(out.data(), static_cast<std::uint32_t>(9U + m->block.size()));
        out[4] = std::byte{7};
        WriteBe32(out.data() + 5, m->index);
        WriteBe32(out.data() + 9, m->begin);
        if (!m->block.empty()) {
            std::memcpy(out.data() + 13, m->block.data(), m->block.size());
        }
        return out;
    }
    if (const auto* m = std::get_if<WireCancel>(&msg)) {
        std::vector<std::byte> out(17);
        WriteBe32(out.data(), 13U);
        out[4] = std::byte{8};
        WriteBe32(out.data() + 5, m->index);
        WriteBe32(out.data() + 9, m->begin);
        WriteBe32(out.data() + 13, m->length);
        return out;
    }
    if (const auto* m = std::get_if<WirePort>(&msg)) {
        std::vector<std::byte> out(7);
        WriteBe32(out.data(), 3U);
        out[4] = std::byte{9};
        WriteBe16(out.data() + 5, m->listen_port);
        return out;
    }
    if (const auto* m = std::get_if<WireHashRequest>(&msg)) {
        std::vector<std::byte> out(53);
        WriteBe32(out.data(), 49U);
        out[4] = std::byte{21};
        std::memcpy(out.data() + 5, m->pieces_root.data(), 32U);
        WriteBe32(out.data() + 37, m->base_layer);
        WriteBe32(out.data() + 41, m->index);
        WriteBe32(out.data() + 45, m->length);
        WriteBe32(out.data() + 49, m->proof_layers);
        return out;
    }
    if (const auto* m = std::get_if<WireHashes>(&msg)) {
        const std::size_t hashes_bytes = m->hashes.size() * 32U;
        std::vector<std::byte> out(53U + hashes_bytes);
        WriteBe32(out.data(), static_cast<std::uint32_t>(49U + hashes_bytes));
        out[4] = std::byte{22};
        std::memcpy(out.data() + 5, m->pieces_root.data(), 32U);
        WriteBe32(out.data() + 37, m->base_layer);
        WriteBe32(out.data() + 41, m->index);
        WriteBe32(out.data() + 45, m->length);
        WriteBe32(out.data() + 49, m->proof_layers);
        for (std::size_t i = 0; i < m->hashes.size(); ++i) {
            std::memcpy(out.data() + 53U + i * 32U, m->hashes[i].data(), 32U);
        }
        return out;
    }
    if (const auto* m = std::get_if<WireHashReject>(&msg)) {
        std::vector<std::byte> out(53);
        WriteBe32(out.data(), 49U);
        out[4] = std::byte{23};
        std::memcpy(out.data() + 5, m->pieces_root.data(), 32U);
        WriteBe32(out.data() + 37, m->base_layer);
        WriteBe32(out.data() + 41, m->index);
        WriteBe32(out.data() + 45, m->length);
        WriteBe32(out.data() + 49, m->proof_layers);
        return out;
    }
    const auto& m = std::get<WireExtended>(msg);
    std::vector<std::byte> out(6 + m.payload.size());
    WriteBe32(out.data(), static_cast<std::uint32_t>(2U + m.payload.size()));
    out[4] = std::byte{20};
    out[5] = static_cast<std::byte>(m.ext_id);
    if (!m.payload.empty()) {
        std::memcpy(out.data() + 6, m.payload.data(), m.payload.size());
    }
    return out;
}

Result<std::optional<WireMessage>> TryDecodeWireMessage(std::span<const std::byte> buffer,
                                                        std::size_t& consumed) {
    consumed = 0;
    if (buffer.size() < 4U) {
        return std::optional<WireMessage>{std::nullopt};
    }

    const std::uint32_t length = ReadBe32(buffer.data());
    if (length > kMaxWireFrameBytes) {
        return MakeError(ErrorCode::ProtocolError, "Wire frame length exceeds maximum");
    }
    if (buffer.size() < 4U + length) {
        return std::optional<WireMessage>{std::nullopt};
    }

    consumed = 4U + length;
    if (length == 0U) {
        return std::optional<WireMessage>{WireKeepAlive{}};
    }

    const std::uint8_t id = std::to_integer<std::uint8_t>(buffer[4]);
    const auto payload = buffer.subspan(5U, length - 1U);

    switch (id) {
    case 0:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid Choke length");
        return std::optional<WireMessage>{WireChoke{}};
    case 1:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid Unchoke length");
        return std::optional<WireMessage>{WireUnchoke{}};
    case 2:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid Interested length");
        return std::optional<WireMessage>{WireInterested{}};
    case 3:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid NotInterested length");
        return std::optional<WireMessage>{WireNotInterested{}};
    case 4:
        if (payload.size() != 4U)
            return MakeError(ErrorCode::ProtocolError, "Invalid Have length");
        return std::optional<WireMessage>{WireHave{ReadBe32(payload.data())}};
    case 5:
        return std::optional<WireMessage>{
            WireBitfield{std::vector<std::byte>(payload.begin(), payload.end())}};
    case 6:
        if (payload.size() != 12U)
            return MakeError(ErrorCode::ProtocolError, "Invalid Request length");
        return std::optional<WireMessage>{WireRequest{
            ReadBe32(payload.data()), ReadBe32(payload.data() + 4), ReadBe32(payload.data() + 8)}};
    case 7:
        if (payload.size() < 8U)
            return MakeError(ErrorCode::ProtocolError, "Invalid Piece length");
        return std::optional<WireMessage>{
            WirePiece{ReadBe32(payload.data()), ReadBe32(payload.data() + 4),
                      std::vector<std::byte>(payload.begin() + 8, payload.end())}};
    case 8:
        if (payload.size() != 12U)
            return MakeError(ErrorCode::ProtocolError, "Invalid Cancel length");
        return std::optional<WireMessage>{WireCancel{
            ReadBe32(payload.data()), ReadBe32(payload.data() + 4), ReadBe32(payload.data() + 8)}};
    case 9:
        if (payload.size() != 2U)
            return MakeError(ErrorCode::ProtocolError, "Invalid Port length");
        return std::optional<WireMessage>{WirePort{ReadBe16(payload.data())}};
    case 13:
        if (payload.size() != 4U)
            return MakeError(ErrorCode::ProtocolError, "Invalid SuggestPiece length");
        return std::optional<WireMessage>{WireSuggestPiece{ReadBe32(payload.data())}};
    case 14:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid HaveAll length");
        return std::optional<WireMessage>{WireHaveAll{}};
    case 15:
        if (!payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid HaveNone length");
        return std::optional<WireMessage>{WireHaveNone{}};
    case 16:
        if (payload.size() != 12U)
            return MakeError(ErrorCode::ProtocolError, "Invalid RejectRequest length");
        return std::optional<WireMessage>{WireRejectRequest{
            ReadBe32(payload.data()), ReadBe32(payload.data() + 4), ReadBe32(payload.data() + 8)}};
    case 17:
        if (payload.size() != 4U)
            return MakeError(ErrorCode::ProtocolError, "Invalid AllowedFast length");
        return std::optional<WireMessage>{WireAllowedFast{ReadBe32(payload.data())}};
    case 20:
        if (payload.empty())
            return MakeError(ErrorCode::ProtocolError, "Invalid Extended length");
        return std::optional<WireMessage>{
            WireExtended{std::to_integer<std::uint8_t>(payload[0]),
                         std::vector<std::byte>(payload.begin() + 1, payload.end())}};
    case 21: {
        if (payload.size() != 48U) {
            return MakeError(ErrorCode::ProtocolError, "Invalid HashRequest length");
        }
        WireHashRequest hr;
        std::memcpy(hr.pieces_root.data(), payload.data(), 32U);
        hr.base_layer = ReadBe32(payload.data() + 32);
        hr.index = ReadBe32(payload.data() + 36);
        hr.length = ReadBe32(payload.data() + 40);
        hr.proof_layers = ReadBe32(payload.data() + 44);
        if (hr.length == 0U || hr.length > 512U) {
            return MakeError(ErrorCode::ProtocolError, "Invalid HashRequest block count");
        }
        return std::optional<WireMessage>{std::move(hr)};
    }
    case 22: {
        if (payload.size() < 48U || ((payload.size() - 48U) % 32U) != 0U) {
            return MakeError(ErrorCode::ProtocolError, "Invalid Hashes length");
        }
        WireHashes hs;
        std::memcpy(hs.pieces_root.data(), payload.data(), 32U);
        hs.base_layer = ReadBe32(payload.data() + 32);
        hs.index = ReadBe32(payload.data() + 36);
        hs.length = ReadBe32(payload.data() + 40);
        hs.proof_layers = ReadBe32(payload.data() + 44);
        const std::size_t n = (payload.size() - 48U) / 32U;
        if (hs.length == 0U || hs.length > 512U || n < hs.length) {
            return MakeError(ErrorCode::ProtocolError, "Invalid Hashes count");
        }
        hs.hashes.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::memcpy(hs.hashes[i].data(), payload.data() + 48U + i * 32U, 32U);
        }
        return std::optional<WireMessage>{std::move(hs)};
    }
    case 23: {
        if (payload.size() != 48U) {
            return MakeError(ErrorCode::ProtocolError, "Invalid HashReject length");
        }
        WireHashReject hr;
        std::memcpy(hr.pieces_root.data(), payload.data(), 32U);
        hr.base_layer = ReadBe32(payload.data() + 32);
        hr.index = ReadBe32(payload.data() + 36);
        hr.length = ReadBe32(payload.data() + 40);
        hr.proof_layers = ReadBe32(payload.data() + 44);
        return std::optional<WireMessage>{std::move(hr)};
    }
    default:
        return std::optional<WireMessage>{std::nullopt};
    }
}

bool ValidateBitfield(std::span<const std::byte> bitfield, std::uint32_t piece_count) noexcept {
    const std::size_t expected_bytes = (static_cast<std::size_t>(piece_count) + 7U) / 8U;
    if (bitfield.size() != expected_bytes) {
        return false;
    }
    if (piece_count == 0U || bitfield.empty()) {
        return true;
    }
    const std::uint32_t rem = piece_count % 8U;
    if (rem != 0U) {
        const auto spare_mask = static_cast<std::uint8_t>((1U << (8U - rem)) - 1U);
        if ((std::to_integer<std::uint8_t>(bitfield.back()) & spare_mask) != 0U) {
            return false;
        }
    }
    return true;
}

std::vector<std::uint32_t> GenerateAllowedFastSet(const IpAddress& peer_ip,
                                                  const InfoHash& info_hash,
                                                  std::uint32_t piece_count,
                                                  std::uint32_t max_count) {
    std::vector<std::uint32_t> out;
    if (piece_count == 0U || max_count == 0U) {
        return out;
    }
    const std::uint32_t target = std::min(piece_count, max_count);
    out.reserve(target);

    std::vector<std::byte> x;
    if (peer_ip.IsV4()) {
        const auto& v4 = peer_ip.AsV4();
        x.reserve(4U + info_hash.size());
        x.push_back(static_cast<std::byte>(v4[0]));
        x.push_back(static_cast<std::byte>(v4[1]));
        x.push_back(static_cast<std::byte>(v4[2]));
        x.push_back(std::byte{0});
    } else {
        const auto& v6 = peer_ip.AsV6();
        x.reserve(8U + info_hash.size());
        for (std::size_t i = 0U; i < 8U; ++i) {
            x.push_back(static_cast<std::byte>(v6[i]));
        }
    }
    x.insert(x.end(), info_hash.begin(), info_hash.end());

    std::array<std::byte, 20> hash = Sha1Digest(x);
    for (std::uint32_t iter = 0U; iter < 1000U && out.size() < target; ++iter) {
        for (std::size_t i = 0U; i < 5U && out.size() < target; ++i) {
            const std::uint32_t val = ReadBe32(hash.data() + i * 4U);
            const std::uint32_t idx = val % piece_count;
            if (std::find(out.begin(), out.end(), idx) == out.end()) {
                out.push_back(idx);
            }
        }
        if (out.size() < target) {
            hash = Sha1Digest(hash);
        }
    }
    return out;
}

} // namespace harbour
