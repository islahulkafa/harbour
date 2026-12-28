#include "peer/peer_codec.hpp"

#include <cstring>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

[[nodiscard]] HarbourIpAddr ToFfiIp(const IpAddress& ip) noexcept {
    HarbourIpAddr out{};
    if (ip.IsV4()) {
        out.is_v6 = false;
        const auto& v4 = ip.AsV4();
        std::memcpy(out.bytes, v4.data(), 4U);
    } else {
        out.is_v6 = true;
        const auto& v6 = ip.AsV6();
        std::memcpy(out.bytes, v6.data(), 16U);
    }
    return out;
}

} // namespace

std::array<std::byte, kHandshakeSize> EncodeHandshake(const PeerHandshake& hs) noexcept {
    HarbourPeerHandshake ffi_hs{};
    std::memcpy(ffi_hs.reserved, hs.reserved.data(), 8U);
    std::memcpy(ffi_hs.info_hash, hs.info_hash.data(), 20U);
    std::memcpy(ffi_hs.peer_id, hs.peer_id.data(), 20U);

    std::array<std::byte, kHandshakeSize> out{};
    harbour_rs_peer_encode_handshake(&ffi_hs, reinterpret_cast<std::uint8_t*>(out.data()));
    return out;
}

Result<bool> TryDecodeHandshake(std::span<const std::byte> buffer, PeerHandshake& out) {
    bool complete = false;
    HarbourPeerHandshake ffi_hs{};
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        buffer.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(buffer.data());
    const auto status =
        harbour_rs_peer_try_decode_handshake(ptr, buffer.size(), &complete, &ffi_hs, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    if (!complete) {
        return false;
    }
    std::memcpy(out.reserved.data(), ffi_hs.reserved, 8U);
    std::memcpy(out.info_hash.data(), ffi_hs.info_hash, 20U);
    std::memcpy(out.peer_id.data(), ffi_hs.peer_id, 20U);
    return true;
}

std::vector<std::byte> EncodeWireMessage(const WireMessage& msg) {
    HarbourWireMessage ffi_msg{};
    const std::uint8_t* payload_ptr = nullptr;
    std::size_t payload_len = 0U;
    std::vector<std::uint8_t> hashes_flat;

    if (std::holds_alternative<WireKeepAlive>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_KEEP_ALIVE;
    } else if (std::holds_alternative<WireChoke>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_CHOKE;
    } else if (std::holds_alternative<WireUnchoke>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_UNCHOKE;
    } else if (std::holds_alternative<WireInterested>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_INTERESTED;
    } else if (std::holds_alternative<WireNotInterested>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_NOT_INTERESTED;
    } else if (const auto* m = std::get_if<WireHave>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HAVE;
        ffi_msg.piece_index = m->piece_index;
    } else if (const auto* m = std::get_if<WireBitfield>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_BITFIELD;
        payload_ptr = m->bitfield.empty()
                          ? nullptr
                          : reinterpret_cast<const std::uint8_t*>(m->bitfield.data());
        payload_len = m->bitfield.size();
    } else if (const auto* m = std::get_if<WireRequest>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_REQUEST;
        ffi_msg.index = m->index;
        ffi_msg.begin = m->begin;
        ffi_msg.length = m->length;
    } else if (const auto* m = std::get_if<WirePiece>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_PIECE;
        ffi_msg.index = m->index;
        ffi_msg.begin = m->begin;
        payload_ptr =
            m->block.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(m->block.data());
        payload_len = m->block.size();
    } else if (const auto* m = std::get_if<WireCancel>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_CANCEL;
        ffi_msg.index = m->index;
        ffi_msg.begin = m->begin;
        ffi_msg.length = m->length;
    } else if (const auto* m = std::get_if<WirePort>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_PORT;
        ffi_msg.listen_port = m->listen_port;
    } else if (const auto* m = std::get_if<WireSuggestPiece>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_SUGGEST_PIECE;
        ffi_msg.piece_index = m->piece_index;
    } else if (std::holds_alternative<WireHaveAll>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HAVE_ALL;
    } else if (std::holds_alternative<WireHaveNone>(msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HAVE_NONE;
    } else if (const auto* m = std::get_if<WireRejectRequest>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_REJECT_REQUEST;
        ffi_msg.index = m->index;
        ffi_msg.begin = m->begin;
        ffi_msg.length = m->length;
    } else if (const auto* m = std::get_if<WireAllowedFast>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_ALLOWED_FAST;
        ffi_msg.piece_index = m->piece_index;
    } else if (const auto* m = std::get_if<WireExtended>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_EXTENDED;
        ffi_msg.ext_id = m->ext_id;
        payload_ptr =
            m->payload.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(m->payload.data());
        payload_len = m->payload.size();
    } else if (const auto* m = std::get_if<WireHashRequest>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HASH_REQUEST;
        std::memcpy(ffi_msg.pieces_root, m->pieces_root.data(), 32U);
        ffi_msg.base_layer = m->base_layer;
        ffi_msg.index = m->index;
        ffi_msg.length = m->length;
        ffi_msg.proof_layers = m->proof_layers;
    } else if (const auto* m = std::get_if<WireHashes>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HASHES;
        std::memcpy(ffi_msg.pieces_root, m->pieces_root.data(), 32U);
        ffi_msg.base_layer = m->base_layer;
        ffi_msg.index = m->index;
        ffi_msg.length = m->length;
        ffi_msg.proof_layers = m->proof_layers;
        if (!m->hashes.empty()) {
            hashes_flat.resize(m->hashes.size() * 32U);
            std::memcpy(hashes_flat.data(), m->hashes.data(), hashes_flat.size());
            payload_ptr = hashes_flat.data();
            payload_len = hashes_flat.size();
        }
    } else if (const auto* m = std::get_if<WireHashReject>(&msg)) {
        ffi_msg.tag = HARBOUR_WIRE_HASH_REJECT;
        std::memcpy(ffi_msg.pieces_root, m->pieces_root.data(), 32U);
        ffi_msg.base_layer = m->base_layer;
        ffi_msg.index = m->index;
        ffi_msg.length = m->length;
        ffi_msg.proof_layers = m->proof_layers;
    }

    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes err;
    if (harbour_rs_peer_encode_message(&ffi_msg, payload_ptr, payload_len, &out.raw, &err.raw) !=
        HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<std::optional<WireMessage>> TryDecodeWireMessage(std::span<const std::byte> buffer,
                                                        std::size_t& consumed) {
    consumed = 0;
    bool has_msg = false;
    ffi::ScopedWireMessage decoded;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        buffer.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(buffer.data());
    const auto status = harbour_rs_peer_try_decode_message(
        ptr, buffer.size(), &consumed, &has_msg, &decoded.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    if (!has_msg) {
        return std::optional<WireMessage>{std::nullopt};
    }

    const auto& m = decoded.raw;
    switch (static_cast<HarbourWireMessageTag>(m.tag)) {
    case HARBOUR_WIRE_KEEP_ALIVE:
        return std::optional<WireMessage>{WireKeepAlive{}};
    case HARBOUR_WIRE_CHOKE:
        return std::optional<WireMessage>{WireChoke{}};
    case HARBOUR_WIRE_UNCHOKE:
        return std::optional<WireMessage>{WireUnchoke{}};
    case HARBOUR_WIRE_INTERESTED:
        return std::optional<WireMessage>{WireInterested{}};
    case HARBOUR_WIRE_NOT_INTERESTED:
        return std::optional<WireMessage>{WireNotInterested{}};
    case HARBOUR_WIRE_HAVE:
        return std::optional<WireMessage>{WireHave{m.piece_index}};
    case HARBOUR_WIRE_BITFIELD:
        return std::optional<WireMessage>{WireBitfield{ffi::FfiBytesToVector(m.payload)}};
    case HARBOUR_WIRE_REQUEST:
        return std::optional<WireMessage>{WireRequest{m.index, m.begin, m.length}};
    case HARBOUR_WIRE_PIECE:
        return std::optional<WireMessage>{
            WirePiece{m.index, m.begin, ffi::FfiBytesToVector(m.payload)}};
    case HARBOUR_WIRE_CANCEL:
        return std::optional<WireMessage>{WireCancel{m.index, m.begin, m.length}};
    case HARBOUR_WIRE_PORT:
        return std::optional<WireMessage>{WirePort{m.listen_port}};
    case HARBOUR_WIRE_SUGGEST_PIECE:
        return std::optional<WireMessage>{WireSuggestPiece{m.piece_index}};
    case HARBOUR_WIRE_HAVE_ALL:
        return std::optional<WireMessage>{WireHaveAll{}};
    case HARBOUR_WIRE_HAVE_NONE:
        return std::optional<WireMessage>{WireHaveNone{}};
    case HARBOUR_WIRE_REJECT_REQUEST:
        return std::optional<WireMessage>{WireRejectRequest{m.index, m.begin, m.length}};
    case HARBOUR_WIRE_ALLOWED_FAST:
        return std::optional<WireMessage>{WireAllowedFast{m.piece_index}};
    case HARBOUR_WIRE_EXTENDED:
        return std::optional<WireMessage>{WireExtended{m.ext_id, ffi::FfiBytesToVector(m.payload)}};
    case HARBOUR_WIRE_HASH_REQUEST: {
        WireHashRequest hr;
        std::memcpy(hr.pieces_root.data(), m.pieces_root, 32U);
        hr.base_layer = m.base_layer;
        hr.index = m.index;
        hr.length = m.length;
        hr.proof_layers = m.proof_layers;
        return std::optional<WireMessage>{std::move(hr)};
    }
    case HARBOUR_WIRE_HASHES: {
        WireHashes hs;
        std::memcpy(hs.pieces_root.data(), m.pieces_root, 32U);
        hs.base_layer = m.base_layer;
        hs.index = m.index;
        hs.length = m.length;
        hs.proof_layers = m.proof_layers;
        const std::size_t n = m.payload.len / 32U;
        hs.hashes.resize(n);
        if (n > 0 && m.payload.data != nullptr) {
            std::memcpy(hs.hashes.data(), m.payload.data, n * 32U);
        }
        return std::optional<WireMessage>{std::move(hs)};
    }
    case HARBOUR_WIRE_HASH_REJECT: {
        WireHashReject hr;
        std::memcpy(hr.pieces_root.data(), m.pieces_root, 32U);
        hr.base_layer = m.base_layer;
        hr.index = m.index;
        hr.length = m.length;
        hr.proof_layers = m.proof_layers;
        return std::optional<WireMessage>{std::move(hr)};
    }
    }
    return std::optional<WireMessage>{std::nullopt};
}

bool ValidateBitfield(std::span<const std::byte> bitfield, std::uint32_t piece_count) noexcept {
    const auto* ptr =
        bitfield.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(bitfield.data());
    return harbour_rs_peer_validate_bitfield(ptr, bitfield.size(), piece_count);
}

std::vector<std::uint32_t> GenerateAllowedFastSet(const IpAddress& peer_ip,
                                                  const InfoHash& info_hash,
                                                  std::uint32_t piece_count,
                                                  std::uint32_t max_count) {
    const HarbourIpAddr ip = ToFfiIp(peer_ip);
    ffi::ScopedFfiLimbs out;
    if (harbour_rs_peer_allowed_fast_set(
            &ip, reinterpret_cast<const std::uint8_t*>(info_hash.data()),
            piece_count, max_count, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

} // namespace harbour
