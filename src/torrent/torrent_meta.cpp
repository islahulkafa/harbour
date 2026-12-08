#include "torrent/torrent_meta.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <limits>
#include <set>
#include <string_view>

#include "bencode/bencode.hpp"

namespace harbour {

namespace {

[[nodiscard]] bool IsSafePathComponent(std::string_view part) noexcept {
    if (part.empty() || part == "." || part == "..") {
        return false;
    }
    for (unsigned char c : std::string_view(part)) {
        if (c == '\0' || c == '/' || c == '\\' || c == ':' || c < 0x20U) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<TorrentMeta> ParseInfoDictValue(
    const BencodeDict& info,
    std::span<const std::byte> raw_info
) {
    TorrentMeta meta;
    meta.raw_info_bytes.assign(raw_info.begin(), raw_info.end());
    meta.info_hash = Sha1Digest(raw_info);

    const auto name_it = info.find("name");
    if (name_it == info.end() || !name_it->second.IsBytes()) {
        return MakeError(ErrorCode::ParseError, "Torrent info missing 'name'");
    }
    const std::string& name = *name_it->second.AsBytes();
    if (!IsSafePathComponent(name)) {
        return MakeError(ErrorCode::ParseError, "Unsafe torrent root 'name'");
    }
    meta.name = name;

    const auto plen_it = info.find("piece length");
    if (plen_it == info.end() || !plen_it->second.IsInt()) {
        return MakeError(ErrorCode::ParseError, "Torrent info missing 'piece length'");
    }
    const std::int64_t plen = *plen_it->second.AsInt();
    if (plen <= 0 || plen > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) {
        return MakeError(ErrorCode::OutOfRange, "Invalid torrent 'piece length'");
    }
    meta.piece_length = static_cast<std::uint32_t>(plen);

    const auto pieces_it = info.find("pieces");
    if (pieces_it == info.end() || !pieces_it->second.IsBytes()) {
        return MakeError(ErrorCode::ParseError, "Torrent info missing 'pieces'");
    }
    const std::string& pieces_str = *pieces_it->second.AsBytes();
    if (pieces_str.size() % 20U != 0U) {
        return MakeError(ErrorCode::ParseError, "Torrent 'pieces' length is not a multiple of 20");
    }
    const std::size_t piece_count = pieces_str.size() / 20U;
    meta.piece_hashes.resize(piece_count);
    for (std::size_t i = 0; i < piece_count; ++i) {
        std::memcpy(meta.piece_hashes[i].data(), pieces_str.data() + i * 20U, 20U);
    }

    if (const auto priv_it = info.find("private"); priv_it != info.end()) {
        if (const auto* priv = priv_it->second.AsInt()) {
            meta.is_private = (*priv == 1);
        }
    }

    const auto files_it = info.find("files");
    const auto len_it = info.find("length");
    if (files_it != info.end() && len_it != info.end()) {
        return MakeError(ErrorCode::ParseError, "Torrent info has both 'length' and 'files'");
    }

    if (len_it != info.end()) {
        const auto* file_len = len_it->second.AsInt();
        if (file_len == nullptr || *file_len < 0) {
            return MakeError(ErrorCode::ParseError, "Invalid single-file 'length'");
        }
        meta.total_length = static_cast<std::uint64_t>(*file_len);
        meta.files.push_back(TorrentFileEntry{
            .relative_path = std::filesystem::path(meta.name),
            .length = meta.total_length,
            .offset = 0
        });
    } else if (files_it != info.end()) {
        const auto* files_list = files_it->second.AsList();
        if (files_list == nullptr || files_list->empty()) {
            return MakeError(ErrorCode::ParseError, "Invalid multi-file 'files' list");
        }
        std::set<std::string> seen_paths;
        std::uint64_t running_offset = 0;
        for (const auto& entry_val : *files_list) {
            const auto* entry = entry_val.AsDict();
            if (entry == nullptr) {
                return MakeError(ErrorCode::ParseError, "Torrent file entry is not a dictionary");
            }
            const auto flen_it = entry->find("length");
            const auto fpath_it = entry->find("path");
            if (flen_it == entry->end() || !flen_it->second.IsInt() ||
                fpath_it == entry->end() || !fpath_it->second.IsList()) {
                return MakeError(ErrorCode::ParseError, "Torrent file entry missing length or path");
            }
            const std::int64_t flen = *flen_it->second.AsInt();
            if (flen < 0) {
                return MakeError(ErrorCode::OutOfRange, "Negative file length in torrent");
            }
            const auto ulen = static_cast<std::uint64_t>(flen);
            if (running_offset > std::numeric_limits<std::uint64_t>::max() - ulen) {
                return MakeError(ErrorCode::OutOfRange, "Torrent total byte size overflow");
            }

            const auto* path_list = fpath_it->second.AsList();
            if (path_list->empty()) {
                return MakeError(ErrorCode::ParseError, "Empty file path list in torrent");
            }

            std::filesystem::path rel_path(meta.name);
            for (const auto& seg_val : *path_list) {
                const auto* seg = seg_val.AsBytes();
                if (seg == nullptr || !IsSafePathComponent(*seg)) {
                    return MakeError(ErrorCode::ParseError, "Unsafe path component in torrent");
                }
                rel_path /= *seg;
            }
            const std::string normalized = rel_path.generic_string();
            if (!seen_paths.insert(normalized).second) {
                return MakeError(ErrorCode::ParseError, "Duplicate file path in torrent");
            }

            meta.files.push_back(TorrentFileEntry{
                .relative_path = std::move(rel_path),
                .length = ulen,
                .offset = running_offset
            });
            running_offset += ulen;
        }
        meta.total_length = running_offset;
    } else {
        return MakeError(ErrorCode::ParseError, "Torrent info missing 'length' and 'files'");
    }

    const std::uint64_t expected_pieces = meta.total_length == 0ULL
        ? 0ULL
        : (meta.total_length + meta.piece_length - 1ULL) / meta.piece_length;
    if (expected_pieces != meta.piece_hashes.size()) {
        return MakeError(ErrorCode::ParseError, "Torrent 'pieces' count does not match total length");
    }

    return meta;
}

} // namespace

std::string ToHex(std::span<const std::byte> bytes) {
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (std::byte b : bytes) {
        out += std::format("{:02x}", static_cast<unsigned int>(b));
    }
    return out;
}

std::string TorrentMeta::InfoHashHex() const {
    return ToHex(info_hash);
}

Result<TorrentMeta> ParseInfoDictionary(std::span<const std::byte> raw_info) {
    auto decoded = DecodeBencode(raw_info);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* info_dict = decoded->AsDict();
    if (info_dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Info slice is not a Bencode dictionary");
    }
    return ParseInfoDictValue(*info_dict, raw_info);
}

Result<TorrentMeta> ParseTorrentBytes(std::span<const std::byte> data) {
    auto decoded = DecodeTorrentWithRawInfo(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto& [root_val, raw_info] = *decoded;
    const auto* root = root_val.AsDict();
    if (root == nullptr) {
        return MakeError(ErrorCode::ParseError, "Torrent root must be a dictionary");
    }
    const auto info_it = root->find("info");
    if (info_it == root->end() || !info_it->second.IsDict()) {
        return MakeError(ErrorCode::ParseError, "Torrent missing 'info' dictionary");
    }

    auto meta = ParseInfoDictValue(*info_it->second.AsDict(), raw_info);
    if (!meta) {
        return std::unexpected(meta.error());
    }

    if (const auto alist_it = root->find("announce-list"); alist_it != root->end()) {
        if (const auto* tiers = alist_it->second.AsList()) {
            for (const auto& tier_val : *tiers) {
                const auto* tier_list = tier_val.AsList();
                if (tier_list == nullptr) {
                    continue;
                }
                std::vector<std::string> tier;
                for (const auto& url_val : *tier_list) {
                    if (const auto* url = url_val.AsBytes(); url != nullptr && !url->empty()) {
                        tier.push_back(*url);
                    }
                }
                if (!tier.empty()) {
                    meta->tracker_tiers.push_back(std::move(tier));
                }
            }
        }
    }

    if (const auto ann_it = root->find("announce"); ann_it != root->end()) {
        if (const auto* ann = ann_it->second.AsBytes(); ann != nullptr && !ann->empty()) {
            bool already_listed = false;
            for (const auto& tier : meta->tracker_tiers) {
                if (std::ranges::find(tier, *ann) != tier.end()) {
                    already_listed = true;
                    break;
                }
            }
            if (!already_listed) {
                meta->tracker_tiers.insert(meta->tracker_tiers.begin(), std::vector<std::string>{*ann});
            }
        }
    }

    if (const auto ul_it = root->find("url-list"); ul_it != root->end()) {
        auto add_ws = [&](const std::string& u) {
            if ((u.starts_with("http://") || u.starts_with("https://")) &&
                std::ranges::find(meta->web_seeds, u) == meta->web_seeds.end()) {
                meta->web_seeds.push_back(u);
            }
        };
        if (const auto* single = ul_it->second.AsBytes()) {
            add_ws(*single);
        } else if (const auto* list = ul_it->second.AsList()) {
            for (const auto& elem : *list) {
                if (const auto* s = elem.AsBytes()) {
                    add_ws(*s);
                }
            }
        }
    }

    return meta;
}

} // namespace harbour
