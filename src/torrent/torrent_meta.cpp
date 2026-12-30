#include "torrent/torrent_meta.hpp"

#include <cstring>
#include <format>
#include <string_view>
#include <system_error>

#include "core/rust_ffi.hpp"
#include "core/version.hpp"

namespace harbour {

namespace {

void AppendPathPart(std::filesystem::path& path, const std::uint8_t* data, std::size_t len) {
    path /= std::string_view(reinterpret_cast<const char*>(data), len);
}

extern "C" HarbourFfiStatus NativePathKey(void* context, HarbourByteViewList parts,
                                          HarbourFfiByteView* key) noexcept {
    try {
        std::filesystem::path path;
        for (const auto& part : std::span(parts.items, parts.len)) {
            AppendPathPart(path, part.data, part.len);
        }
        auto& scratch = *static_cast<std::string*>(context);
        scratch = path.generic_string();
        *key = ffi::FfiByteView(std::as_bytes(std::span(scratch)));
        return HARBOUR_FFI_OK;
    } catch (const std::system_error&) {
        return HARBOUR_FFI_PARSE_ERROR;
    } catch (...) {
        return HARBOUR_FFI_INTERNAL_FAULT;
    }
}

Result<TorrentMeta> FromRust(const HarbourTorrentMeta& raw) {
    TorrentMeta out;
    out.version = static_cast<TorrentVersion>(raw.version);
    if (raw.has_v1) {
        out.info_hash_v1.emplace();
        std::memcpy(out.info_hash_v1->data(), raw.info_hash_v1, sizeof(raw.info_hash_v1));
        out.info_hash = *out.info_hash_v1;
    }
    if (raw.has_v2) {
        out.info_hash_v2.emplace();
        std::memcpy(out.info_hash_v2->data(), raw.info_hash_v2, sizeof(raw.info_hash_v2));
        if (!raw.has_v1) {
            out.info_hash = TruncateV2InfoHash(*out.info_hash_v2);
        }
    }
    out.name = ffi::FfiBytesToString(raw.name);
    out.piece_length = raw.piece_length;
    out.total_pieces = raw.total_pieces;
    out.total_length = raw.total_length;
    out.piece_hashes = ffi::FfiFlatHashes<Sha1Hash>(raw.piece_hashes);
    out.raw_info_bytes = ffi::FfiBytesToVector(raw.raw_info);
    out.is_private = raw.is_private;
    out.web_seeds = ffi::FfiBytesListToStrings(raw.web_seeds);
    out.tracker_tiers.reserve(raw.tracker_tiers_len);
    for (const auto& tier : std::span(raw.tracker_tiers, raw.tracker_tiers_len)) {
        out.tracker_tiers.push_back(ffi::FfiBytesListToStrings(tier));
    }
    for (const auto& layer : std::span(raw.piece_layers, raw.piece_layers_len)) {
        Sha256Hash root{};
        std::memcpy(root.data(), layer.root, sizeof(layer.root));
        out.piece_layers.emplace(root, ffi::FfiFlatHashes<Sha256Hash>(layer.hashes));
    }
    out.files.reserve(raw.files_len);
    for (const auto& file : std::span(raw.files, raw.files_len)) {
        TorrentFileEntry entry;
        // Convert each byte-string component with the same native filesystem encoding as before.
        try {
            for (const auto& part : std::span(file.path_parts.items, file.path_parts.len)) {
                AppendPathPart(entry.relative_path, part.data, part.len);
            }
        } catch (const std::system_error&) {
            return MakeError(ErrorCode::ParseError, "Invalid native path encoding in torrent");
        }
        entry.length = file.length;
        entry.offset = file.offset;
        entry.is_pad = file.is_pad;
        entry.first_piece = file.first_piece;
        if (file.has_pieces_root) {
            entry.pieces_root.emplace();
            std::memcpy(entry.pieces_root->data(), file.pieces_root, sizeof(file.pieces_root));
        }
        out.files.push_back(std::move(entry));
    }
    return out;
}

using TorrentParse = decltype(&harbour_rs_torrent_parse_bytes);

Result<TorrentMeta> ParseWithRust(std::span<const std::byte> data, TorrentParse parse) {
    ffi::ScopedTorrentMeta meta;
    ffi::ScopedFfiBytes err;
    std::string path_key_scratch;
    const auto status =
        parse(ffi::FfiByteView(data), NativePathKey, &path_key_scratch, &meta.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    return FromRust(meta.raw);
}

std::vector<HarbourFfiByteView> StringViews(const std::vector<std::string>& strings) {
    std::vector<HarbourFfiByteView> out;
    out.reserve(strings.size());
    for (const auto& str : strings) {
        out.push_back(ffi::FfiByteView(std::as_bytes(std::span(str))));
    }
    return out;
}

} // namespace

InfoHash TruncateV2InfoHash(const Sha256Hash& v2_hash) noexcept {
    InfoHash out{};
    std::memcpy(out.data(), v2_hash.data(), out.size());
    return out;
}

std::optional<InfoHash> TorrentMeta::SecondarySwarmHash() const noexcept {
    if (version == TorrentVersion::Hybrid && info_hash_v2.has_value()) {
        return TruncateV2InfoHash(*info_hash_v2);
    }
    return std::nullopt;
}

std::uint32_t TorrentMeta::PieceSize(std::uint32_t index) const noexcept {
    const std::uint32_t count = PieceCount();
    if (index >= count || piece_length == 0U) {
        return 0U;
    }
    if (version == TorrentVersion::V2) {
        const auto fidx = FileIndexForPiece(index);
        if (!fidx) {
            return 0U;
        }
        const auto& f = files[*fidx];
        const std::uint64_t local_off =
            static_cast<std::uint64_t>(index - f.first_piece) * piece_length;
        if (local_off >= f.length) {
            return 0U;
        }
        const std::uint64_t rem = f.length - local_off;
        return rem < piece_length ? static_cast<std::uint32_t>(rem) : piece_length;
    }
    const std::uint64_t start = static_cast<std::uint64_t>(index) * piece_length;
    if (start >= total_length) {
        return 0U;
    }
    const std::uint64_t rem = total_length - start;
    return rem < piece_length ? static_cast<std::uint32_t>(rem) : piece_length;
}

std::optional<std::size_t> TorrentMeta::FileIndexForPiece(std::uint32_t index) const noexcept {
    if (piece_length == 0U || index >= PieceCount()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        if (f.is_pad || f.length == 0U) {
            continue;
        }
        const std::uint32_t fpieces =
            static_cast<std::uint32_t>((f.length + piece_length - 1ULL) / piece_length);
        if (index >= f.first_piece && index < f.first_piece + fpieces) {
            return i;
        }
    }
    return std::nullopt;
}

std::uint64_t TorrentMeta::PayloadTotalBytes() const noexcept {
    std::uint64_t sum = 0;
    for (const auto& f : files) {
        if (!f.is_pad) {
            sum += f.length;
        }
    }
    return sum;
}

bool TorrentMeta::HasAllPieceLayers() const noexcept {
    if (!HasV2() || piece_length == 0U) {
        return true;
    }
    for (const auto& f : files) {
        if (f.is_pad || f.length <= piece_length || !f.pieces_root.has_value()) {
            continue;
        }
        if (!piece_layers.contains(*f.pieces_root)) {
            return false;
        }
    }
    return true;
}

std::string ToHex(std::span<const std::byte> bytes) {
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (std::byte b : bytes) {
        out += std::format("{:02x}", static_cast<unsigned int>(b));
    }
    return out;
}

std::string TorrentMeta::InfoHashHex() const { return ToHex(info_hash); }

std::string TorrentMeta::InfoHashV2Hex() const {
    return info_hash_v2 ? ToHex(*info_hash_v2) : std::string{};
}

Result<TorrentMeta> ParseInfoDictionary(std::span<const std::byte> raw_info) {
    return ParseWithRust(raw_info, harbour_rs_torrent_parse_info);
}

Result<TorrentMeta> ParseTorrentBytes(std::span<const std::byte> data) {
    return ParseWithRust(data, harbour_rs_torrent_parse_bytes);
}

Result<std::vector<std::byte>> ExportTorrentBytes(const TorrentMeta& meta) {
    std::vector<std::vector<HarbourFfiByteView>> tier_storage;
    tier_storage.reserve(meta.tracker_tiers.size());
    std::vector<HarbourByteViewList> tiers;
    tiers.reserve(meta.tracker_tiers.size());
    for (const auto& urls : meta.tracker_tiers) {
        const auto& views = tier_storage.emplace_back(StringViews(urls));
        tiers.push_back({views.data(), views.size()});
    }
    const auto seeds = StringViews(meta.web_seeds);
    std::vector<HarbourPieceLayerView> layers;
    layers.reserve(meta.piece_layers.size());
    for (const auto& [root, hashes] : meta.piece_layers) {
        auto& view = layers.emplace_back();
        std::memcpy(view.root, root.data(), root.size());
        view.hashes = ffi::FfiByteView(std::as_bytes(std::span(hashes)));
    }
    const HarbourTorrentExportInput input{.raw_info = ffi::FfiByteView(meta.raw_info_bytes),
                                          .tracker_tiers = tiers.data(),
                                          .tracker_tiers_len = tiers.size(),
                                          .piece_layers = layers.data(),
                                          .piece_layers_len = layers.size(),
                                          .web_seeds = {seeds.data(), seeds.size()}};
    const auto created_by = std::string("Harbour/") + std::string(CoreVersion());
    ffi::ScopedFfiBytes bytes;
    ffi::ScopedFfiBytes err;
    const auto status = harbour_rs_torrent_export_bytes(
        &input, ffi::FfiByteView(std::as_bytes(std::span(created_by))), &bytes.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    return bytes.ToVector();
}

} // namespace harbour
