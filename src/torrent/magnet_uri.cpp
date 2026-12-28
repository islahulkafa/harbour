#include "torrent/magnet_uri.hpp"

#include <cstring>

#include "core/rust_ffi.hpp"

namespace harbour {

Result<MagnetUri> ParseMagnetUri(std::string_view uri) {
    ffi::ScopedMagnetUri raw;
    ffi::ScopedFfiBytes err;
    const auto* ptr = uri.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(uri.data());
    const auto status = harbour_rs_magnet_parse(ptr, uri.size(), &raw.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }

    MagnetUri result;
    std::memcpy(result.info_hash.data(), raw.raw.info_hash, 20U);
    if (raw.raw.has_v1) {
        InfoHash v1{};
        std::memcpy(v1.data(), raw.raw.info_hash_v1, 20U);
        result.info_hash_v1 = v1;
    }
    if (raw.raw.has_v2) {
        Sha256Hash v2{};
        std::memcpy(v2.data(), raw.raw.info_hash_v2, 32U);
        result.info_hash_v2 = v2;
    }
    result.display_name = ffi::FfiBytesToString(raw.raw.display_name);
    result.trackers = ffi::FfiBytesListToStrings(raw.raw.trackers);
    result.peer_hints = ffi::FfiBytesListToStrings(raw.raw.peer_hints);
    result.web_seeds = ffi::FfiBytesListToStrings(raw.raw.web_seeds);
    result.select_only.reserve(raw.raw.select_only_len);
    for (std::size_t i = 0; i < raw.raw.select_only_len; ++i) {
        result.select_only.push_back(
            MagnetFileRange{raw.raw.select_only[i].first, raw.raw.select_only[i].last});
    }
    return result;
}

bool IsFileSelectedByMagnet(std::size_t file_index,
                            std::span<const MagnetFileRange> ranges) noexcept {
    if (ranges.empty()) {
        return true;
    }
    for (const auto& r : ranges) {
        if (file_index >= r.first && file_index <= r.last) {
            return true;
        }
    }
    return false;
}

std::vector<FilePriority> BuildFilePrioritiesFromMagnet(const TorrentMeta& meta,
                                                        std::span<const MagnetFileRange> ranges) {
    std::vector<FilePriority> priorities(meta.files.size(), FilePriority::Skip);
    for (std::size_t i = 0; i < meta.files.size(); ++i) {
        if (meta.files[i].is_pad) {
            continue;
        }
        if (IsFileSelectedByMagnet(i, ranges)) {
            priorities[i] = FilePriority::Normal;
        }
    }
    return priorities;
}

std::vector<MagnetFileRange>
ComputeMagnetSelectOnlyRanges(const TorrentMeta& meta, std::span<const FilePriority> priorities) {
    if (meta.files.empty() || priorities.size() != meta.files.size()) {
        return {};
    }
    bool any_non_pad_skipped = false;
    std::vector<MagnetFileRange> ranges;
    for (std::size_t i = 0; i < meta.files.size(); ++i) {
        if (meta.files[i].is_pad) {
            continue;
        }
        if (priorities[i] == FilePriority::Skip) {
            any_non_pad_skipped = true;
            continue;
        }
        if (!ranges.empty() && ranges.back().last + 1U == i) {
            ranges.back().last = i;
        } else {
            ranges.push_back(MagnetFileRange{i, i});
        }
    }
    if (!any_non_pad_skipped) {
        return {};
    }
    return ranges;
}

std::string FormatMagnetUri(const InfoHash& info_hash, std::string_view display_name,
                            std::span<const std::string> trackers,
                            std::span<const MagnetFileRange> select_only) {
    return FormatMagnetUri(info_hash, std::nullopt, display_name, trackers, select_only);
}

std::string FormatMagnetUri(const std::optional<InfoHash>& v1_hash,
                            const std::optional<Sha256Hash>& v2_hash, std::string_view display_name,
                            std::span<const std::string> trackers,
                            std::span<const MagnetFileRange> select_only) {
    std::vector<HarbourFfiByteView> tr_views;
    tr_views.reserve(trackers.size());
    for (const auto& tr : trackers) {
        tr_views.push_back(HarbourFfiByteView{
            .data = tr.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tr.data()),
            .len = tr.size(),
        });
    }
    std::vector<HarbourMagnetRange> so_ranges;
    so_ranges.reserve(select_only.size());
    for (const auto& r : select_only) {
        so_ranges.push_back(HarbourMagnetRange{.first = r.first, .last = r.last});
    }

    const auto* v1 =
        v1_hash.has_value() ? reinterpret_cast<const std::uint8_t*>(v1_hash->data()) : nullptr;
    const auto* v2 =
        v2_hash.has_value() ? reinterpret_cast<const std::uint8_t*>(v2_hash->data()) : nullptr;
    const auto* dn = display_name.empty()
                         ? nullptr
                         : reinterpret_cast<const std::uint8_t*>(display_name.data());

    ffi::ScopedFfiBytes out;
    if (harbour_rs_magnet_format(
            v1, v2, dn, display_name.size(),
            tr_views.empty() ? nullptr : tr_views.data(), tr_views.size(),
            so_ranges.empty() ? nullptr : so_ranges.data(), so_ranges.size(),
            &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToString();
}

} // namespace harbour
