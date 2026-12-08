#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha1.hpp"
#include "crypto/sha256.hpp"

namespace harbour {

using InfoHash = Sha1Hash;

enum class TorrentVersion : std::uint8_t {
    V1 = 1,
    V2 = 2,
    Hybrid = 3
};

enum class FilePriority : std::uint8_t {
    Skip = 0,
    Low = 1,
    Normal = 4,
    High = 7
};

struct TorrentFileEntry {
    std::filesystem::path relative_path;
    std::uint64_t length{0};
    std::uint64_t offset{0};
    bool is_pad{false};
    std::optional<Sha256Hash> pieces_root;
    std::uint32_t first_piece{0};
};

struct TorrentMeta {
    InfoHash info_hash{};
    TorrentVersion version{TorrentVersion::V1};
    std::optional<InfoHash> info_hash_v1;
    std::optional<Sha256Hash> info_hash_v2;
    std::string name;
    std::uint32_t piece_length{0};
    std::uint32_t total_pieces{0};
    std::vector<Sha1Hash> piece_hashes;
    std::map<Sha256Hash, std::vector<Sha256Hash>> piece_layers;
    std::uint64_t total_length{0};
    std::vector<TorrentFileEntry> files;
    std::vector<std::vector<std::string>> tracker_tiers;
    std::vector<std::string> web_seeds;
    bool is_private{false};
    std::vector<std::byte> raw_info_bytes;

    [[nodiscard]] bool HasV1() const noexcept { return info_hash_v1.has_value(); }
    [[nodiscard]] bool HasV2() const noexcept { return info_hash_v2.has_value(); }
    [[nodiscard]] std::optional<InfoHash> SecondarySwarmHash() const noexcept;

    [[nodiscard]] std::uint32_t PieceCount() const noexcept {
        return total_pieces > 0U ? total_pieces : static_cast<std::uint32_t>(piece_hashes.size());
    }

    [[nodiscard]] std::uint32_t PieceSize(std::uint32_t index) const noexcept;
    [[nodiscard]] std::optional<std::size_t> FileIndexForPiece(std::uint32_t index) const noexcept;
    [[nodiscard]] std::uint64_t PayloadTotalBytes() const noexcept;
    [[nodiscard]] bool HasAllPieceLayers() const noexcept;

    [[nodiscard]] std::string InfoHashHex() const;
    [[nodiscard]] std::string InfoHashV2Hex() const;
};

[[nodiscard]] InfoHash TruncateV2InfoHash(const Sha256Hash& v2_hash) noexcept;
[[nodiscard]] std::string ToHex(std::span<const std::byte> bytes);
[[nodiscard]] Result<TorrentMeta> ParseTorrentBytes(std::span<const std::byte> data);
[[nodiscard]] Result<TorrentMeta> ParseInfoDictionary(std::span<const std::byte> raw_info);
[[nodiscard]] Result<std::vector<std::byte>> ExportTorrentBytes(const TorrentMeta& meta);

} // namespace harbour
