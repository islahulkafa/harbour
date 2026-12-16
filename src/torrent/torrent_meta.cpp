#include "torrent/torrent_meta.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <limits>
#include <set>
#include <string_view>

#include "bencode/bencode.hpp"
#include "core/version.hpp"
#include "crypto/merkle_tree.hpp"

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

struct V2TreeFile {
    std::filesystem::path relative_path;
    std::uint64_t length{0};
    std::optional<Sha256Hash> pieces_root;
};

[[nodiscard]] Result<void> WalkFileTree(const BencodeDict& node,
                                        const std::filesystem::path& prefix,
                                        std::vector<V2TreeFile>& out) {
    for (const auto& [key, val] : node) {
        if (key.empty()) {
            const auto* meta = val.AsDict();
            if (meta == nullptr) {
                return MakeError(ErrorCode::ParseError, "V2 file tree leaf must be a dictionary");
            }
            const auto len_it = meta->find("length");
            if (len_it == meta->end() || !len_it->second.IsInt()) {
                return MakeError(ErrorCode::ParseError, "V2 file entry missing length");
            }
            const std::int64_t flen = *len_it->second.AsInt();
            if (flen < 0) {
                return MakeError(ErrorCode::OutOfRange, "Negative file length in v2 file tree");
            }
            V2TreeFile f;
            f.relative_path = prefix;
            f.length = static_cast<std::uint64_t>(flen);
            if (f.length > 0U) {
                const auto root_it = meta->find("pieces root");
                if (root_it == meta->end() || !root_it->second.IsBytes() ||
                    root_it->second.AsBytes()->size() != 32U) {
                    return MakeError(ErrorCode::ParseError,
                                     "Non-empty v2 file missing 32-byte pieces root");
                }
                Sha256Hash root{};
                std::memcpy(root.data(), root_it->second.AsBytes()->data(), 32U);
                f.pieces_root = root;
            }
            out.push_back(std::move(f));
            continue;
        }
        if (!IsSafePathComponent(key)) {
            return MakeError(ErrorCode::ParseError, "Unsafe path component in v2 file tree");
        }
        const auto* child = val.AsDict();
        if (child == nullptr) {
            return MakeError(ErrorCode::ParseError,
                             "V2 file tree directory node must be a dictionary");
        }
        if (auto r = WalkFileTree(*child, prefix / key, out); !r) {
            return r;
        }
    }
    return {};
}

[[nodiscard]] Result<TorrentMeta> ParseInfoDictValue(const BencodeDict& info,
                                                     std::span<const std::byte> raw_info) {
    TorrentMeta meta;
    meta.raw_info_bytes.assign(raw_info.begin(), raw_info.end());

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

    if (const auto priv_it = info.find("private"); priv_it != info.end()) {
        if (const auto* priv = priv_it->second.AsInt()) {
            meta.is_private = (*priv == 1);
        }
    }

    const auto meta_ver_it = info.find("meta version");
    const bool has_v2 = (meta_ver_it != info.end() && meta_ver_it->second.IsInt() &&
                         *meta_ver_it->second.AsInt() == 2);
    if (meta_ver_it != info.end() &&
        (!meta_ver_it->second.IsInt() || *meta_ver_it->second.AsInt() != 2)) {
        return MakeError(ErrorCode::ParseError, "Unsupported torrent meta version");
    }

    const auto pieces_it = info.find("pieces");
    const auto files_it = info.find("files");
    const auto len_it = info.find("length");
    const bool has_v1 = (pieces_it != info.end());

    if (!has_v1 && !has_v2) {
        return MakeError(ErrorCode::ParseError,
                         "Torrent info missing both v1 'pieces' and v2 'meta version'");
    }

    if (has_v2) {
        if (meta.piece_length < kMerkleBlockSize || !std::has_single_bit(meta.piece_length)) {
            return MakeError(ErrorCode::ParseError,
                             "BEP 52 piece length must be a power of 2 >= 16384");
        }
        const auto tree_it = info.find("file tree");
        if (tree_it == info.end() || !tree_it->second.IsDict()) {
            return MakeError(ErrorCode::ParseError, "BEP 52 info missing 'file tree'");
        }
        meta.info_hash_v2 = Sha256Digest(raw_info);
    }

    if (has_v1) {
        meta.info_hash_v1 = Sha1Digest(raw_info);
        if (!pieces_it->second.IsBytes()) {
            return MakeError(ErrorCode::ParseError, "Torrent info 'pieces' is not bytes");
        }
        const std::string& pieces_str = *pieces_it->second.AsBytes();
        if (pieces_str.size() % 20U != 0U) {
            return MakeError(ErrorCode::ParseError,
                             "Torrent 'pieces' length is not a multiple of 20");
        }
        const std::size_t piece_count = pieces_str.size() / 20U;
        meta.piece_hashes.resize(piece_count);
        for (std::size_t i = 0; i < piece_count; ++i) {
            std::memcpy(meta.piece_hashes[i].data(), pieces_str.data() + i * 20U, 20U);
        }

        if (files_it != info.end() && len_it != info.end()) {
            return MakeError(ErrorCode::ParseError, "Torrent info has both 'length' and 'files'");
        }
        if (len_it != info.end()) {
            const auto* file_len = len_it->second.AsInt();
            if (file_len == nullptr || *file_len < 0) {
                return MakeError(ErrorCode::ParseError, "Invalid single-file 'length'");
            }
            meta.total_length = static_cast<std::uint64_t>(*file_len);
            meta.files.push_back(TorrentFileEntry{.relative_path = std::filesystem::path(meta.name),
                                                  .length = meta.total_length,
                                                  .offset = 0,
                                                  .is_pad = false,
                                                  .pieces_root = std::nullopt,
                                                  .first_piece = 0});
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
                    return MakeError(ErrorCode::ParseError,
                                     "Torrent file entry is not a dictionary");
                }
                const auto flen_it = entry->find("length");
                const auto fpath_it = entry->find("path");
                if (flen_it == entry->end() || !flen_it->second.IsInt() ||
                    fpath_it == entry->end() || !fpath_it->second.IsList()) {
                    return MakeError(ErrorCode::ParseError,
                                     "Torrent file entry missing length or path");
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

                bool is_pad = false;
                if (const auto attr_it = entry->find("attr");
                    attr_it != entry->end() && attr_it->second.IsBytes()) {
                    is_pad = attr_it->second.AsBytes()->find('p') != std::string::npos;
                }

                std::filesystem::path rel_path(meta.name);
                for (std::size_t idx = 0; idx < path_list->size(); ++idx) {
                    const auto* seg = (*path_list)[idx].AsBytes();
                    if (seg == nullptr || !IsSafePathComponent(*seg)) {
                        return MakeError(ErrorCode::ParseError, "Unsafe path component in torrent");
                    }
                    if (idx == 0U && *seg == ".pad") {
                        is_pad = true;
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
                    .offset = running_offset,
                    .is_pad = is_pad,
                    .pieces_root = std::nullopt,
                    .first_piece = static_cast<std::uint32_t>(running_offset / meta.piece_length)});
                running_offset += ulen;
            }
            meta.total_length = running_offset;
        } else {
            return MakeError(ErrorCode::ParseError, "Torrent info missing 'length' and 'files'");
        }

        const std::uint64_t expected_pieces =
            meta.total_length == 0ULL
                ? 0ULL
                : (meta.total_length + meta.piece_length - 1ULL) / meta.piece_length;
        if (expected_pieces != meta.piece_hashes.size()) {
            return MakeError(ErrorCode::ParseError,
                             "Torrent 'pieces' count does not match total length");
        }
        meta.total_pieces = static_cast<std::uint32_t>(meta.piece_hashes.size());
    }

    if (has_v2) {
        const auto& tree = *info.at("file tree").AsDict();
        std::vector<V2TreeFile> v2_files;
        bool single_file_tree = false;
        if (tree.size() == 1U) {
            const auto& [k, v] = *tree.begin();
            if (k == meta.name && v.IsDict() && v.AsDict()->contains("") &&
                v.AsDict()->size() == 1U) {
                single_file_tree = true;
                if (auto r = WalkFileTree(*v.AsDict(), std::filesystem::path(meta.name), v2_files);
                    !r) {
                    return std::unexpected(r.error());
                }
            }
        }
        if (!single_file_tree) {
            if (auto r = WalkFileTree(tree, std::filesystem::path(meta.name), v2_files); !r) {
                return std::unexpected(r.error());
            }
        }
        if (v2_files.empty()) {
            return MakeError(ErrorCode::ParseError, "BEP 52 file tree contains no files");
        }

        if (has_v1) {
            meta.version = TorrentVersion::Hybrid;
            std::map<std::string, std::size_t> v1_by_path;
            for (std::size_t i = 0; i < meta.files.size(); ++i) {
                if (!meta.files[i].is_pad) {
                    v1_by_path.emplace(meta.files[i].relative_path.generic_string(), i);
                }
            }
            if (v1_by_path.size() != v2_files.size()) {
                return MakeError(ErrorCode::ParseError,
                                 "Hybrid torrent v1 and v2 file counts differ");
            }
            for (const auto& vf : v2_files) {
                const auto it = v1_by_path.find(vf.relative_path.generic_string());
                if (it == v1_by_path.end()) {
                    return MakeError(ErrorCode::ParseError,
                                     "Hybrid torrent file missing from v1 list");
                }
                auto& target = meta.files[it->second];
                if (target.length != vf.length) {
                    return MakeError(ErrorCode::ParseError, "Hybrid torrent file length mismatch");
                }
                if (target.length > 0U && (target.offset % meta.piece_length) != 0ULL) {
                    return MakeError(ErrorCode::ParseError,
                                     "Hybrid torrent non-empty file is not piece-aligned");
                }
                target.pieces_root = vf.pieces_root;
                target.first_piece = static_cast<std::uint32_t>(target.offset / meta.piece_length);
            }
            meta.info_hash = *meta.info_hash_v1;
        } else {
            meta.version = TorrentVersion::V2;
            std::uint32_t running_piece = 0;
            for (const auto& vf : v2_files) {
                const std::uint64_t fpieces =
                    vf.length == 0U ? 0ULL
                                    : (vf.length + meta.piece_length - 1ULL) / meta.piece_length;
                meta.files.push_back(TorrentFileEntry{
                    .relative_path = vf.relative_path,
                    .length = vf.length,
                    .offset = static_cast<std::uint64_t>(running_piece) * meta.piece_length,
                    .is_pad = false,
                    .pieces_root = vf.pieces_root,
                    .first_piece = running_piece});
                running_piece += static_cast<std::uint32_t>(fpieces);
            }
            meta.total_pieces = running_piece;
            meta.total_length = static_cast<std::uint64_t>(running_piece) * meta.piece_length;
            meta.info_hash = TruncateV2InfoHash(*meta.info_hash_v2);
        }
    } else {
        meta.version = TorrentVersion::V1;
        meta.info_hash = *meta.info_hash_v1;
    }

    return meta;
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
                meta->tracker_tiers.insert(meta->tracker_tiers.begin(),
                                           std::vector<std::string>{*ann});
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

    if (const auto pl_it = root->find("piece layers"); pl_it != root->end()) {
        const auto* pl_dict = pl_it->second.AsDict();
        if (pl_dict == nullptr) {
            return MakeError(ErrorCode::ParseError, "Torrent 'piece layers' must be a dictionary");
        }
        std::map<Sha256Hash, std::uint64_t> expected_roots;
        for (const auto& f : meta->files) {
            if (!f.is_pad && f.length > meta->piece_length && f.pieces_root.has_value()) {
                expected_roots.emplace(*f.pieces_root, f.length);
            }
        }
        for (const auto& [root_key, layer_val] : *pl_dict) {
            if (root_key.size() != 32U || !layer_val.IsBytes()) {
                return MakeError(ErrorCode::ParseError, "Invalid piece layer entry");
            }
            Sha256Hash root_hash{};
            std::memcpy(root_hash.data(), root_key.data(), 32U);
            const auto exp_it = expected_roots.find(root_hash);
            if (exp_it == expected_roots.end()) {
                continue;
            }
            const std::uint64_t expected_count =
                (exp_it->second + meta->piece_length - 1ULL) / meta->piece_length;
            const std::string& raw_layer = *layer_val.AsBytes();
            if (raw_layer.size() != expected_count * 32ULL) {
                return MakeError(ErrorCode::ParseError, "Piece layer byte length mismatch");
            }
            std::vector<Sha256Hash> layer(expected_count);
            for (std::size_t i = 0; i < expected_count; ++i) {
                std::memcpy(layer[i].data(), raw_layer.data() + i * 32U, 32U);
            }
            if (ComputeFileRootFromPieceLayer(layer, meta->piece_length) != root_hash) {
                return MakeError(ErrorCode::ParseError, "Piece layer Merkle root mismatch");
            }
            meta->piece_layers.emplace(root_hash, std::move(layer));
        }
    }

    return meta;
}

Result<std::vector<std::byte>> ExportTorrentBytes(const TorrentMeta& meta) {
    if (meta.raw_info_bytes.empty()) {
        return MakeError(ErrorCode::InvalidArgument,
                         "Cannot export .torrent before metadata has been resolved");
    }

    std::vector<std::byte> out;
    out.push_back(std::byte{'d'});

    auto append_key_val = [&](std::string_view key, const BencodeValue& val) {
        const auto enc_k = EncodeBencode(BencodeValue{std::string(key)});
        const auto enc_v = EncodeBencode(val);
        out.insert(out.end(), enc_k.begin(), enc_k.end());
        out.insert(out.end(), enc_v.begin(), enc_v.end());
    };

    std::string primary_announce;
    BencodeList announce_list;
    for (const auto& tier : meta.tracker_tiers) {
        BencodeList tier_list;
        for (const auto& url : tier) {
            if (!url.empty()) {
                if (primary_announce.empty()) {
                    primary_announce = url;
                }
                tier_list.emplace_back(url);
            }
        }
        if (!tier_list.empty()) {
            announce_list.emplace_back(std::move(tier_list));
        }
    }

    if (!primary_announce.empty()) {
        append_key_val("announce", BencodeValue{primary_announce});
    }
    if (!announce_list.empty()) {
        append_key_val("announce-list", BencodeValue{std::move(announce_list)});
    }
    append_key_val("created by",
                   BencodeValue{std::string("Harbour/") + std::string(CoreVersion())});

    {
        const auto info_k = EncodeBencode(BencodeValue{std::string("info")});
        out.insert(out.end(), info_k.begin(), info_k.end());
        out.insert(out.end(), meta.raw_info_bytes.begin(), meta.raw_info_bytes.end());
    }

    if (!meta.piece_layers.empty()) {
        BencodeDict pl;
        for (const auto& [root, hashes] : meta.piece_layers) {
            std::string raw;
            raw.reserve(hashes.size() * 32U);
            for (const auto& h : hashes) {
                raw.append(reinterpret_cast<const char*>(h.data()), 32U);
            }
            pl.emplace(std::string(reinterpret_cast<const char*>(root.data()), 32U),
                       BencodeValue{std::move(raw)});
        }
        append_key_val("piece layers", BencodeValue{std::move(pl)});
    }

    if (!meta.web_seeds.empty()) {
        BencodeList ws_list;
        for (const auto& ws : meta.web_seeds) {
            if (!ws.empty()) {
                ws_list.emplace_back(ws);
            }
        }
        if (!ws_list.empty()) {
            append_key_val("url-list", BencodeValue{std::move(ws_list)});
        }
    }

    out.push_back(std::byte{'e'});
    return out;
}

} // namespace harbour
