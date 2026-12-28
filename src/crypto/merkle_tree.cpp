#include "crypto/merkle_tree.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::vector<Sha256Hash> BytesToHashes(const ffi::ScopedFfiBytes& bytes) {
    const std::size_t count = bytes.raw.len / 32U;
    std::vector<Sha256Hash> out(count);
    if (count > 0 && bytes.raw.data != nullptr) {
        std::memcpy(out.data(), bytes.raw.data, count * 32U);
    }
    return out;
}

} // namespace

const Sha256Hash& MerkleZeroHash(std::uint32_t height) noexcept {
    static const std::array<Sha256Hash, 64> zeros = [] {
        std::array<Sha256Hash, 64> out{};
        for (std::size_t h = 0; h < out.size(); ++h) {
            harbour_rs_merkle_zero_hash(
                static_cast<std::uint32_t>(h),
                reinterpret_cast<std::uint8_t*>(out[h].data())
            );
        }
        return out;
    }();
    return zeros[std::min<std::size_t>(height, zeros.size() - 1U)];
}

Sha256Hash HashPair(const Sha256Hash& left, const Sha256Hash& right) noexcept {
    Sha256Hash out{};
    harbour_rs_merkle_hash_pair(
        reinterpret_cast<const std::uint8_t*>(left.data()),
        reinterpret_cast<const std::uint8_t*>(right.data()),
        reinterpret_cast<std::uint8_t*>(out.data())
    );
    return out;
}

std::uint32_t MerkleTreeHeight(std::uint64_t leaf_count) noexcept {
    if (leaf_count <= 1ULL) {
        return 0U;
    }
    return static_cast<std::uint32_t>(std::bit_width(leaf_count - 1ULL));
}

std::uint32_t PieceLayerHeight(std::uint32_t piece_length) noexcept {
    const std::uint32_t blocks = std::max(1U, piece_length / kMerkleBlockSize);
    return static_cast<std::uint32_t>(std::countr_zero(blocks));
}

std::uint32_t NextPow2U32(std::uint32_t v) noexcept {
    if (v <= 1U) {
        return 1U;
    }
    return std::bit_ceil(v);
}

std::vector<Sha256Hash> ComputeBlockHashes(std::span<const std::byte> piece_data) {
    ffi::ScopedFfiBytes out;
    const auto* ptr =
        piece_data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(piece_data.data());
    if (harbour_rs_merkle_compute_block_hashes(ptr, piece_data.size(), &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return BytesToHashes(out);
}

Sha256Hash ComputePieceRootFromBlocks(
    std::span<const Sha256Hash> block_hashes,
    std::uint32_t piece_length,
    bool pad_to_piece_length
) {
    Sha256Hash root{};
    const auto* ptr =
        block_hashes.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(block_hashes.data());
    harbour_rs_merkle_compute_piece_root_from_blocks(
        ptr, block_hashes.size(), piece_length, pad_to_piece_length,
        reinterpret_cast<std::uint8_t*>(root.data())
    );
    return root;
}

Sha256Hash ComputePieceRoot(
    std::span<const std::byte> piece_data,
    std::uint32_t piece_length,
    bool pad_to_piece_length
) {
    Sha256Hash root{};
    const auto* ptr =
        piece_data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(piece_data.data());
    harbour_rs_merkle_compute_piece_root(
        ptr, piece_data.size(), piece_length, pad_to_piece_length,
        reinterpret_cast<std::uint8_t*>(root.data())
    );
    return root;
}

Sha256Hash ComputeFileRootFromPieceLayer(
    std::span<const Sha256Hash> piece_hashes,
    std::uint32_t piece_length
) {
    Sha256Hash root{};
    const auto* ptr =
        piece_hashes.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(piece_hashes.data());
    harbour_rs_merkle_compute_file_root(
        ptr, piece_hashes.size(), piece_length,
        reinterpret_cast<std::uint8_t*>(root.data())
    );
    return root;
}

std::vector<Sha256Hash> BuildUncleProof(
    std::span<const Sha256Hash> base_nodes,
    std::uint32_t base_height,
    std::uint32_t index,
    std::uint32_t length,
    std::uint32_t proof_layers
) {
    ffi::ScopedFfiBytes out;
    const auto* ptr =
        base_nodes.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(base_nodes.data());
    if (harbour_rs_merkle_build_uncle_proof(
            ptr, base_nodes.size(), base_height, index, length, proof_layers, &out.raw
        ) != HARBOUR_FFI_OK) {
        return {};
    }
    return BytesToHashes(out);
}

bool VerifyMerkleProof(
    const Sha256Hash& expected_root,
    std::uint32_t base_height,
    std::uint32_t index,
    std::span<const Sha256Hash> hashes,
    std::span<const Sha256Hash> uncles
) {
    const auto* h_ptr =
        hashes.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(hashes.data());
    const auto* u_ptr =
        uncles.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(uncles.data());
    return harbour_rs_merkle_verify_proof(
        reinterpret_cast<const std::uint8_t*>(expected_root.data()),
        base_height, index,
        h_ptr, hashes.size(),
        u_ptr, uncles.size()
    );
}

} // namespace harbour
