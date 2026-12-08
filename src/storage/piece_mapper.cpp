#include "storage/piece_mapper.hpp"

#include <algorithm>

namespace harbour {

PieceMapper::PieceMapper(TorrentMeta meta) : meta_(std::move(meta)) {}

std::vector<FileSlice> PieceMapper::MapPieceRange(
    std::uint32_t piece,
    std::uint32_t offset,
    std::uint32_t length
) const {
    std::vector<FileSlice> slices;
    const std::uint32_t p_size = meta_.PieceSize(piece);
    if (length == 0U || p_size == 0U || offset >= p_size) {
        return slices;
    }

    const std::uint64_t clamped_len = std::min<std::uint64_t>(length, p_size - offset);
    const std::uint64_t global_start =
        static_cast<std::uint64_t>(piece) * meta_.piece_length + offset;
    const std::uint64_t global_end = global_start + clamped_len;

    for (std::size_t i = 0; i < meta_.files.size(); ++i) {
        const auto& f = meta_.files[i];
        if (f.length == 0U) {
            continue;
        }
        const std::uint64_t f_start = f.offset;
        const std::uint64_t f_end = f.offset + f.length;
        if (f_end <= global_start) {
            continue;
        }
        if (f_start >= global_end) {
            break;
        }
        const std::uint64_t overlap_start = std::max(global_start, f_start);
        const std::uint64_t overlap_end = std::min(global_end, f_end);
        slices.push_back(FileSlice{
            .file_index = i,
            .file_offset = overlap_start - f_start,
            .length = overlap_end - overlap_start,
            .is_pad = f.is_pad
        });
    }
    return slices;
}

bool PieceMapper::IsPieceWanted(
    std::uint32_t piece,
    std::span<const FilePriority> priorities
) const noexcept {
    const std::uint32_t p_size = meta_.PieceSize(piece);
    if (p_size == 0U) {
        return false;
    }
    const std::uint64_t piece_start = static_cast<std::uint64_t>(piece) * meta_.piece_length;
    const std::uint64_t piece_end = piece_start + p_size;
    for (std::size_t i = 0; i < meta_.files.size(); ++i) {
        const auto& f = meta_.files[i];
        if (f.is_pad || f.length == 0U) {
            continue;
        }
        const std::uint64_t file_start = f.offset;
        const std::uint64_t file_end = f.offset + f.length;
        if (file_end > piece_start && file_start < piece_end) {
            const FilePriority prio = i < priorities.size() ? priorities[i] : FilePriority::Normal;
            if (prio != FilePriority::Skip) {
                return true;
            }
        }
    }
    return false;
}

bool PieceMapper::IsBoundaryPiece(
    std::uint32_t piece,
    std::span<const FilePriority> priorities
) const noexcept {
    const std::uint32_t p_size = meta_.PieceSize(piece);
    if (p_size == 0U) {
        return false;
    }
    bool has_wanted = false;
    bool has_skipped = false;
    const std::uint64_t piece_start = static_cast<std::uint64_t>(piece) * meta_.piece_length;
    const std::uint64_t piece_end = piece_start + p_size;
    for (std::size_t i = 0; i < meta_.files.size(); ++i) {
        const auto& f = meta_.files[i];
        if (f.is_pad || f.length == 0U) {
            continue;
        }
        const std::uint64_t file_start = f.offset;
        const std::uint64_t file_end = f.offset + f.length;
        if (file_end > piece_start && file_start < piece_end) {
            const FilePriority prio = i < priorities.size() ? priorities[i] : FilePriority::Normal;
            if (prio == FilePriority::Skip) {
                has_skipped = true;
            } else {
                has_wanted = true;
            }
            if (has_wanted && has_skipped) {
                return true;
            }
        }
    }
    return has_wanted && has_skipped;
}

} // namespace harbour
