#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha256.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

inline constexpr std::uint32_t kBlockSize = 16384U;
inline constexpr std::uint32_t kMaxWireFrameBytes = 131072U + 64U;
inline constexpr std::size_t kHandshakeSize = 68U;

struct PeerHandshake {
    std::array<std::byte, 8> reserved{};
    InfoHash info_hash{};
    std::array<std::byte, 20> peer_id{};

    [[nodiscard]] bool SupportsExtensions() const noexcept {
        return (reserved[5] & std::byte{0x10}) != std::byte{0};
    }

    [[nodiscard]] bool SupportsDht() const noexcept {
        return (reserved[7] & std::byte{0x01}) != std::byte{0};
    }

    [[nodiscard]] bool SupportsV2() const noexcept {
        return (reserved[7] & std::byte{0x10}) != std::byte{0};
    }

    void SetSupportsExtensions(bool enabled = true) noexcept {
        if (enabled)
            reserved[5] |= std::byte{0x10};
        else
            reserved[5] &= ~std::byte{0x10};
    }

    void SetSupportsDht(bool enabled = true) noexcept {
        if (enabled)
            reserved[7] |= std::byte{0x01};
        else
            reserved[7] &= ~std::byte{0x01};
    }

    void SetSupportsV2(bool enabled = true) noexcept {
        if (enabled)
            reserved[7] |= std::byte{0x10};
        else
            reserved[7] &= ~std::byte{0x10};
    }
};

struct WireKeepAlive {};
struct WireChoke {};
struct WireUnchoke {};
struct WireInterested {};
struct WireNotInterested {};
struct WireHave {
    std::uint32_t piece_index{0};
};
struct WireBitfield {
    std::vector<std::byte> bitfield;
};
struct WireRequest {
    std::uint32_t index{0};
    std::uint32_t begin{0};
    std::uint32_t length{0};
};
struct WirePiece {
    std::uint32_t index{0};
    std::uint32_t begin{0};
    std::vector<std::byte> block;
};
struct WireCancel {
    std::uint32_t index{0};
    std::uint32_t begin{0};
    std::uint32_t length{0};
};
struct WirePort {
    std::uint16_t listen_port{0};
};
struct WireExtended {
    std::uint8_t ext_id{0};
    std::vector<std::byte> payload;
};
struct WireHashRequest {
    Sha256Hash pieces_root{};
    std::uint32_t base_layer{0};
    std::uint32_t index{0};
    std::uint32_t length{0};
    std::uint32_t proof_layers{0};
};
struct WireHashes {
    Sha256Hash pieces_root{};
    std::uint32_t base_layer{0};
    std::uint32_t index{0};
    std::uint32_t length{0};
    std::uint32_t proof_layers{0};
    std::vector<Sha256Hash> hashes;
};
struct WireHashReject {
    Sha256Hash pieces_root{};
    std::uint32_t base_layer{0};
    std::uint32_t index{0};
    std::uint32_t length{0};
    std::uint32_t proof_layers{0};
};

using WireMessage =
    std::variant<WireKeepAlive, WireChoke, WireUnchoke, WireInterested, WireNotInterested, WireHave,
                 WireBitfield, WireRequest, WirePiece, WireCancel, WirePort, WireExtended,
                 WireHashRequest, WireHashes, WireHashReject>;

[[nodiscard]] std::array<std::byte, kHandshakeSize>
EncodeHandshake(const PeerHandshake& hs) noexcept;
[[nodiscard]] Result<bool> TryDecodeHandshake(std::span<const std::byte> buffer,
                                              PeerHandshake& out);

[[nodiscard]] std::vector<std::byte> EncodeWireMessage(const WireMessage& msg);
[[nodiscard]] Result<std::optional<WireMessage>>
TryDecodeWireMessage(std::span<const std::byte> buffer, std::size_t& consumed);

[[nodiscard]] bool ValidateBitfield(std::span<const std::byte> bitfield,
                                    std::uint32_t piece_count) noexcept;

} // namespace harbour
