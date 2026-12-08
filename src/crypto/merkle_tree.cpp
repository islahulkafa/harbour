#include "crypto/merkle_tree.hpp"

#include <algorithm>
#include <array>
#include <bit>

namespace harbour {

const Sha256Hash& MerkleZeroHash(std::uint32_t height) noexcept {
    static const std::array<Sha256Hash, 64> zeros = [] {
        std::array<Sha256Hash, 64> out{};
        for (std::size_t h = 1; h < out.size(); ++h) {
            out[h] = HashPair(out[h - 1U], out[h - 1U]);
        }
        return out;
    }();
    return zeros[std::min<std::size_t>(height, zeros.size() - 1U)];
}

Sha256Hash HashPair(const Sha256Hash& left, const Sha256Hash& right) noexcept {
    Sha256 sha;
    sha.Update(left);
    sha.Update(right);
    return sha.Finalize();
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
    std::vector<Sha256Hash> out;
    if (piece_data.empty()) {
        return out;
    }
    const std::size_t count = (piece_data.size() + kMerkleBlockSize - 1U) / kMerkleBlockSize;
    out.reserve(count);
    for (std::size_t off = 0; off < piece_data.size(); off += kMerkleBlockSize) {
        const std::size_t len = std::min<std::size_t>(kMerkleBlockSize, piece_data.size() - off);
        out.push_back(Sha256Digest(piece_data.subspan(off, len)));
    }
    return out;
}

Sha256Hash ComputePieceRootFromBlocks(
    std::span<const Sha256Hash> block_hashes,
    std::uint32_t piece_length,
    bool pad_to_piece_length
) {
    if (block_hashes.empty()) {
        return MerkleZeroHash(pad_to_piece_length ? PieceLayerHeight(piece_length) : 0U);
    }
    const std::uint32_t min_blocks = pad_to_piece_length
        ? std::max(1U, piece_length / kMerkleBlockSize)
        : 1U;
    const std::uint32_t target =
        std::max(min_blocks, NextPow2U32(static_cast<std::uint32_t>(block_hashes.size())));

    std::vector<Sha256Hash> level(block_hashes.begin(), block_hashes.end());
    level.resize(target, MerkleZeroHash(0U));
    while (level.size() > 1U) {
        std::vector<Sha256Hash> next;
        next.reserve(level.size() / 2U);
        for (std::size_t i = 0; i < level.size(); i += 2U) {
            next.push_back(HashPair(level[i], level[i + 1U]));
        }
        level = std::move(next);
    }
    return level[0];
}

Sha256Hash ComputePieceRoot(
    std::span<const std::byte> piece_data,
    std::uint32_t piece_length,
    bool pad_to_piece_length
) {
    const auto blocks = ComputeBlockHashes(piece_data);
    return ComputePieceRootFromBlocks(blocks, piece_length, pad_to_piece_length);
}

Sha256Hash ComputeFileRootFromPieceLayer(
    std::span<const Sha256Hash> piece_hashes,
    std::uint32_t piece_length
) {
    if (piece_hashes.empty()) {
        return MerkleZeroHash(0U);
    }
    const std::uint32_t base_h = PieceLayerHeight(piece_length);
    const std::uint32_t target = NextPow2U32(static_cast<std::uint32_t>(piece_hashes.size()));
    std::vector<Sha256Hash> level(piece_hashes.begin(), piece_hashes.end());
    level.resize(target, MerkleZeroHash(base_h));
    while (level.size() > 1U) {
        std::vector<Sha256Hash> next;
        next.reserve(level.size() / 2U);
        for (std::size_t i = 0; i < level.size(); i += 2U) {
            next.push_back(HashPair(level[i], level[i + 1U]));
        }
        level = std::move(next);
    }
    return level[0];
}

std::vector<Sha256Hash> BuildUncleProof(
    std::span<const Sha256Hash> base_nodes,
    std::uint32_t base_height,
    std::uint32_t index,
    std::uint32_t length,
    std::uint32_t proof_layers
) {
    std::vector<Sha256Hash> uncles;
    if (proof_layers == 0U || base_nodes.empty() || length == 0U) {
        return uncles;
    }

    const std::uint32_t pow2_n = NextPow2U32(static_cast<std::uint32_t>(base_nodes.size()));
    std::vector<Sha256Hash> level(base_nodes.begin(), base_nodes.end());
    level.resize(pow2_n, MerkleZeroHash(base_height));

    const std::uint32_t span = NextPow2U32(length);
    const std::uint32_t skip_levels = static_cast<std::uint32_t>(std::countr_zero(span));
    std::uint32_t cur_h = base_height;
    std::uint32_t cur_idx = index;

    for (std::uint32_t s = 0; s < skip_levels && level.size() > 1U; ++s) {
        std::vector<Sha256Hash> next;
        next.reserve(level.size() / 2U);
        for (std::size_t i = 0; i < level.size(); i += 2U) {
            next.push_back(HashPair(level[i], level[i + 1U]));
        }
        level = std::move(next);
        ++cur_h;
        cur_idx >>= 1U;
    }

    for (std::uint32_t p = 0; p < proof_layers && level.size() > 1U; ++p) {
        const std::uint32_t sibling = cur_idx ^ 1U;
        if (sibling < level.size()) {
            uncles.push_back(level[sibling]);
        } else {
            uncles.push_back(MerkleZeroHash(cur_h));
        }

        std::vector<Sha256Hash> next;
        next.reserve(level.size() / 2U);
        for (std::size_t i = 0; i < level.size(); i += 2U) {
            next.push_back(HashPair(level[i], level[i + 1U]));
        }
        level = std::move(next);
        ++cur_h;
        cur_idx >>= 1U;
    }
    return uncles;
}

bool VerifyMerkleProof(
    const Sha256Hash& expected_root,
    std::uint32_t base_height,
    std::uint32_t index,
    std::span<const Sha256Hash> hashes,
    std::span<const Sha256Hash> uncles
) {
    if (hashes.empty()) {
        return false;
    }
    const std::uint32_t span = NextPow2U32(static_cast<std::uint32_t>(hashes.size()));
    if ((index & (span - 1U)) != 0U) {
        return false;
    }

    std::vector<Sha256Hash> level(hashes.begin(), hashes.end());
    level.resize(span, MerkleZeroHash(base_height));
    while (level.size() > 1U) {
        std::vector<Sha256Hash> next;
        next.reserve(level.size() / 2U);
        for (std::size_t i = 0; i < level.size(); i += 2U) {
            next.push_back(HashPair(level[i], level[i + 1U]));
        }
        level = std::move(next);
    }

    Sha256Hash cur = level[0];
    std::uint32_t cur_idx = index >> static_cast<std::uint32_t>(std::countr_zero(span));
    for (const auto& uncle : uncles) {
        if ((cur_idx & 1U) == 0U) {
            cur = HashPair(cur, uncle);
        } else {
            cur = HashPair(uncle, cur);
        }
        cur_idx >>= 1U;
    }
    return cur == expected_root;
}

} // namespace harbour
