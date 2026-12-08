#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "crypto/sha256.hpp"

namespace harbour {

inline constexpr std::uint32_t kMerkleBlockSize = 16384U;

[[nodiscard]] const Sha256Hash& MerkleZeroHash(std::uint32_t height) noexcept;
[[nodiscard]] Sha256Hash HashPair(const Sha256Hash& left, const Sha256Hash& right) noexcept;
[[nodiscard]] std::uint32_t MerkleTreeHeight(std::uint64_t leaf_count) noexcept;
[[nodiscard]] std::uint32_t PieceLayerHeight(std::uint32_t piece_length) noexcept;
[[nodiscard]] std::uint32_t NextPow2U32(std::uint32_t v) noexcept;

[[nodiscard]] std::vector<Sha256Hash> ComputeBlockHashes(
    std::span<const std::byte> piece_data
);

[[nodiscard]] Sha256Hash ComputePieceRoot(
    std::span<const std::byte> piece_data,
    std::uint32_t piece_length,
    bool pad_to_piece_length
);

[[nodiscard]] Sha256Hash ComputePieceRootFromBlocks(
    std::span<const Sha256Hash> block_hashes,
    std::uint32_t piece_length,
    bool pad_to_piece_length
);

[[nodiscard]] Sha256Hash ComputeFileRootFromPieceLayer(
    std::span<const Sha256Hash> piece_hashes,
    std::uint32_t piece_length
);

[[nodiscard]] std::vector<Sha256Hash> BuildUncleProof(
    std::span<const Sha256Hash> base_nodes,
    std::uint32_t base_height,
    std::uint32_t index,
    std::uint32_t length,
    std::uint32_t proof_layers
);

[[nodiscard]] bool VerifyMerkleProof(
    const Sha256Hash& expected_root,
    std::uint32_t base_height,
    std::uint32_t index,
    std::span<const Sha256Hash> hashes,
    std::span<const Sha256Hash> uncles
);

} // namespace harbour
