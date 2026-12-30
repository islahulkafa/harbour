#include "torrent/resume_data.hpp"

#include <cstring>
#include <string_view>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

std::vector<std::uint8_t> PackPieces(const std::vector<bool>& bits) {
    const std::size_t bytes = bits.size() / 8U + (bits.size() % 8U != 0U);
    std::vector<std::uint8_t> packed(bytes);
    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (bits[i]) {
            packed[i / 8U] |= static_cast<std::uint8_t>(1U << (7U - i % 8U));
        }
    }
    return packed;
}

std::vector<bool> UnpackPieces(const HarbourFfiBytes& packed, std::size_t piece_count) {
    std::vector<bool> bits(piece_count, false);
    for (std::size_t i = 0; i < piece_count && i / 8U < packed.len; ++i) {
        bits[i] = (packed.data[i / 8U] & (1U << (7U - i % 8U))) != 0U;
    }
    return bits;
}

// Encode only borrows these byte slices; cap = 0 distinguishes them from owned FFI buffers.
HarbourFfiBytes BorrowedBytes(std::span<const std::byte> bytes) noexcept {
    const auto view = ffi::FfiByteView(bytes);
    return {const_cast<std::uint8_t*>(view.data), view.len, 0};
}

HarbourFfiBytes BorrowedString(std::string_view str) noexcept {
    return BorrowedBytes(std::as_bytes(std::span(str)));
}

std::vector<HarbourFfiBytes> BorrowedStrings(const std::vector<std::string>& strings) {
    std::vector<HarbourFfiBytes> out;
    out.reserve(strings.size());
    for (const auto& str : strings) {
        out.push_back(BorrowedString(str));
    }
    return out;
}

HarbourFfiBytesList ToList(std::vector<HarbourFfiBytes>& strings) noexcept {
    return {strings.data(), strings.size(), 0};
}

} // namespace

std::vector<std::byte> EncodeResumeData(const ResumeData& resume) {
    const auto pieces = PackPieces(resume.have_pieces);
    std::vector<std::uint8_t> priorities;
    priorities.reserve(resume.file_priorities.size());
    for (const auto priority : resume.file_priorities) {
        priorities.push_back(static_cast<std::uint8_t>(priority));
    }
    auto trackers = BorrowedStrings(resume.trackers);
    auto tags = BorrowedStrings(resume.tags);
    auto web_seeds = BorrowedStrings(resume.web_seeds);
    std::vector<HarbourFileRename> renames;
    renames.reserve(resume.file_path_overrides.size());
    for (const auto& [index, path] : resume.file_path_overrides) {
        renames.push_back({index, BorrowedString(path)});
    }
    std::vector<HarbourPieceLayer> layers;
    layers.reserve(resume.piece_layers.size());
    for (const auto& [root, hashes] : resume.piece_layers) {
        auto& layer = layers.emplace_back();
        std::memcpy(layer.root, root.data(), root.size());
        layer.hashes = BorrowedBytes(std::as_bytes(std::span(hashes)));
    }

    HarbourResumeData raw{};
    std::memcpy(raw.info_hash, resume.info_hash.data(), resume.info_hash.size());
    raw.has_info_hash_v2 = resume.info_hash_v2.has_value();
    if (raw.has_info_hash_v2) {
        std::memcpy(raw.info_hash_v2, resume.info_hash_v2->data(), resume.info_hash_v2->size());
    }
    raw.name = BorrowedString(resume.name);
    raw.save_path = BorrowedString(resume.save_path);
    raw.piece_count = resume.have_pieces.size();
    raw.pieces = BorrowedBytes(std::as_bytes(std::span(pieces)));
    raw.file_priorities = BorrowedBytes(std::as_bytes(std::span(priorities)));
    raw.uploaded_bytes = resume.uploaded_bytes;
    raw.downloaded_bytes = resume.downloaded_bytes;
    raw.paused = resume.paused;
    raw.sequential = resume.sequential;
    raw.trackers = ToList(trackers);
    raw.added_unix_time = resume.added_unix_time;
    raw.completed_unix_time = resume.completed_unix_time;
    raw.saved_unix_time = resume.saved_unix_time;
    raw.category = BorrowedString(resume.category);
    raw.tags = ToList(tags);
    raw.queue_position = resume.queue_position;
    raw.seeding_seconds = resume.seeding_seconds;
    raw.download_limit_bps = resume.download_limit_bps;
    raw.upload_limit_bps = resume.upload_limit_bps;
    raw.web_seeds = ToList(web_seeds);
    raw.seed_ratio_override = resume.seed_ratio_override;
    raw.seed_time_override_minutes = resume.seed_time_override_minutes;
    raw.completion_mode_override = resume.completion_mode_override;
    raw.completion_pending = resume.completion_pending;
    raw.final_save_path = BorrowedString(resume.final_save_path);
    raw.uses_incomplete_ext = resume.uses_incomplete_ext;
    raw.first_last_piece_priority = resume.first_last_piece_priority;
    raw.super_seeding = resume.super_seeding;
    raw.auto_tmm = resume.auto_tmm;
    raw.file_renames = renames.data();
    raw.file_renames_len = renames.size();
    raw.piece_layers = layers.data();
    raw.piece_layers_len = layers.size();

    ffi::ScopedFfiBytes bytes;
    if (harbour_rs_resume_encode(&raw, &bytes.raw, nullptr) != HARBOUR_FFI_OK) {
        return {};
    }
    return bytes.ToVector();
}

Result<ResumeData> DecodeResumeData(std::span<const std::byte> data) {
    ffi::ScopedResumeData owned;
    ffi::ScopedFfiBytes err;
    const auto status = harbour_rs_resume_decode(ffi::FfiByteView(data), &owned.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    const auto& raw = owned.raw;
    ResumeData out;
    std::memcpy(out.info_hash.data(), raw.info_hash, sizeof(raw.info_hash));
    if (raw.has_info_hash_v2) {
        out.info_hash_v2.emplace();
        std::memcpy(out.info_hash_v2->data(), raw.info_hash_v2, sizeof(raw.info_hash_v2));
    }
    out.name = ffi::FfiBytesToString(raw.name);
    out.save_path = ffi::FfiBytesToString(raw.save_path);
    out.have_pieces = UnpackPieces(raw.pieces, raw.piece_count);
    out.file_priorities.reserve(raw.file_priorities.len);
    for (const auto value : std::span(raw.file_priorities.data, raw.file_priorities.len)) {
        out.file_priorities.push_back(static_cast<FilePriority>(value));
    }
    out.uploaded_bytes = raw.uploaded_bytes;
    out.downloaded_bytes = raw.downloaded_bytes;
    out.paused = raw.paused;
    out.sequential = raw.sequential;
    out.trackers = ffi::FfiBytesListToStrings(raw.trackers);
    out.added_unix_time = raw.added_unix_time;
    out.completed_unix_time = raw.completed_unix_time;
    out.saved_unix_time = raw.saved_unix_time;
    out.category = ffi::FfiBytesToString(raw.category);
    out.tags = ffi::FfiBytesListToStrings(raw.tags);
    out.queue_position = raw.queue_position;
    out.seeding_seconds = raw.seeding_seconds;
    out.download_limit_bps = raw.download_limit_bps;
    out.upload_limit_bps = raw.upload_limit_bps;
    out.web_seeds = ffi::FfiBytesListToStrings(raw.web_seeds);
    out.seed_ratio_override = raw.seed_ratio_override;
    out.seed_time_override_minutes = raw.seed_time_override_minutes;
    out.completion_mode_override = raw.completion_mode_override;
    out.completion_pending = raw.completion_pending;
    out.final_save_path = ffi::FfiBytesToString(raw.final_save_path);
    out.uses_incomplete_ext = raw.uses_incomplete_ext;
    out.first_last_piece_priority = raw.first_last_piece_priority;
    out.super_seeding = raw.super_seeding;
    out.auto_tmm = raw.auto_tmm;
    for (const auto& rename : std::span(raw.file_renames, raw.file_renames_len)) {
        out.file_path_overrides.emplace(rename.index, ffi::FfiBytesToString(rename.path));
    }
    for (const auto& layer : std::span(raw.piece_layers, raw.piece_layers_len)) {
        Sha256Hash root{};
        std::memcpy(root.data(), layer.root, sizeof(layer.root));
        out.piece_layers.emplace(root, ffi::FfiFlatHashes<Sha256Hash>(layer.hashes));
    }
    return out;
}

} // namespace harbour
