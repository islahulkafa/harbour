#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

using InfoHash = Sha1Hash;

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
};

struct TorrentMeta {
    InfoHash info_hash{};
    std::string name;
    std::uint32_t piece_length{0};
    std::vector<Sha1Hash> piece_hashes;
    std::uint64_t total_length{0};
    std::vector<TorrentFileEntry> files;
    std::vector<std::vector<std::string>> tracker_tiers;
    std::vector<std::string> web_seeds;
    bool is_private{false};
    std::vector<std::byte> raw_info_bytes;

    [[nodiscard]] std::uint32_t PieceCount() const noexcept {
        return static_cast<std::uint32_t>(piece_hashes.size());
    }

    [[nodiscard]] std::uint32_t PieceSize(std::uint32_t index) const noexcept {
        if (index >= piece_hashes.size() || piece_length == 0U) {
            return 0U;
        }
        const std::uint64_t start = static_cast<std::uint64_t>(index) * piece_length;
        if (start >= total_length) {
            return 0U;
        }
        const std::uint64_t rem = total_length - start;
        return rem < piece_length ? static_cast<std::uint32_t>(rem) : piece_length;
    }

    [[nodiscard]] std::string InfoHashHex() const;
};

[[nodiscard]] std::string ToHex(std::span<const std::byte> bytes);
[[nodiscard]] Result<TorrentMeta> ParseTorrentBytes(std::span<const std::byte> data);
[[nodiscard]] Result<TorrentMeta> ParseInfoDictionary(std::span<const std::byte> raw_info);

} // namespace harbour
