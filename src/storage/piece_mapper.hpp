#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha256.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct FileSlice {
    std::size_t file_index{0};
    std::uint64_t file_offset{0};
    std::uint64_t length{0};
    bool is_pad{false};
};

class PieceMapper {
public:
    explicit PieceMapper(TorrentMeta meta);

    [[nodiscard]] const TorrentMeta& Meta() const noexcept { return meta_; }
    void SetPieceLayers(std::map<Sha256Hash, std::vector<Sha256Hash>> layers) {
        meta_.piece_layers = std::move(layers);
    }
    [[nodiscard]] Result<void> UpdateFilePath(
        std::size_t file_index,
        std::filesystem::path new_relative_path
    );
    [[nodiscard]] std::vector<FileSlice> MapPieceRange(
        std::uint32_t piece,
        std::uint32_t offset,
        std::uint32_t length
    ) const;

    [[nodiscard]] bool IsPieceWanted(
        std::uint32_t piece,
        std::span<const FilePriority> priorities
    ) const noexcept;

    [[nodiscard]] bool IsBoundaryPiece(
        std::uint32_t piece,
        std::span<const FilePriority> priorities
    ) const noexcept;

private:
    TorrentMeta meta_;
};

[[nodiscard]] Result<std::filesystem::path> ValidateSafeRelativePath(std::string_view rel_path);

} // namespace harbour
