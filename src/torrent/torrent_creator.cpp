#include "torrent/torrent_creator.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <fstream>
#include <map>

#include "bencode/bencode.hpp"
#include "crypto/merkle_tree.hpp"
#include "crypto/sha1.hpp"
#include "crypto/sha256.hpp"

namespace harbour {

namespace {

struct SourceFileEntry {
    std::filesystem::path disk_path;
    std::vector<std::string> path_parts;
    std::uint64_t length{0};
    Sha256Hash pieces_root{};
    std::vector<Sha256Hash> piece_layer;
};

void InsertIntoFileTree(
    BencodeDict& root_dict,
    const std::vector<std::string>& parts,
    std::uint64_t length,
    const Sha256Hash& pieces_root
) {
    BencodeDict* cur = &root_dict;
    for (const auto& part : parts) {
        auto [it, inserted] = cur->emplace(part, BencodeValue{BencodeDict{}});
        cur = it->second.AsDictMut();
    }
    BencodeDict leaf;
    leaf.emplace("length", BencodeValue{static_cast<std::int64_t>(length)});
    if (length > 0U) {
        leaf.emplace(
            "pieces root",
            BencodeValue{std::string(reinterpret_cast<const char*>(pieces_root.data()), 32U)}
        );
    }
    cur->emplace("", BencodeValue{std::move(leaf)});
}

} // namespace

std::uint32_t AutoSelectPieceLength(std::uint64_t total_bytes) noexcept {
    constexpr std::uint32_t kMinPiece = 16384U;
    constexpr std::uint32_t kMaxPiece = 16U * 1024U * 1024U;
    std::uint32_t piece = kMinPiece;
    while (piece < kMaxPiece && total_bytes / piece > 1500ULL) {
        piece *= 2U;
    }
    return piece;
}

Result<std::vector<std::byte>> CreateTorrentBytes(
    const TorrentCreateOptions& opts,
    const TorrentCreateProgressCb& progress_cb,
    std::stop_token stop_token
) {
    if (opts.source_path.empty()) {
        return MakeError(ErrorCode::InvalidArgument, "Source path is empty");
    }
    std::error_code ec;
    if (!std::filesystem::exists(opts.source_path, ec)) {
        return MakeError(ErrorCode::NotFound, "Source path does not exist");
    }

    const bool is_dir = std::filesystem::is_directory(opts.source_path, ec);
    std::vector<SourceFileEntry> files;
    std::uint64_t total_bytes = 0;

    if (!is_dir) {
        const auto sz = std::filesystem::file_size(opts.source_path, ec);
        if (ec || sz == 0U) {
            return MakeError(ErrorCode::InvalidArgument, "Source file is empty or unreadable");
        }
        files.push_back(SourceFileEntry{
            .disk_path = opts.source_path,
            .path_parts = {},
            .length = sz,
            .pieces_root = {},
            .piece_layer = {}
        });
        total_bytes = sz;
    } else {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(opts.source_path, ec)) {
            if (stop_token.stop_requested()) {
                return MakeError(ErrorCode::Cancelled, "Torrent creation cancelled");
            }
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const auto sz = entry.file_size(ec);
            if (ec) {
                continue;
            }
            const auto rel = std::filesystem::relative(entry.path(), opts.source_path, ec);
            if (ec || rel.empty()) {
                continue;
            }
            std::vector<std::string> parts;
            for (const auto& comp : rel) {
                const std::string s = comp.generic_string();
                if (!s.empty() && s != ".") {
                    parts.push_back(s);
                }
            }
            if (parts.empty()) {
                continue;
            }
            files.push_back(SourceFileEntry{
                .disk_path = entry.path(),
                .path_parts = std::move(parts),
                .length = sz,
                .pieces_root = {},
                .piece_layer = {}
            });
            total_bytes += sz;
        }
        if (files.empty() || total_bytes == 0U) {
            return MakeError(ErrorCode::InvalidArgument, "Source directory contains no payload bytes");
        }
        std::sort(files.begin(), files.end(), [](const SourceFileEntry& a, const SourceFileEntry& b) {
            return a.path_parts < b.path_parts;
        });
    }

    std::uint32_t piece_len = opts.piece_length == 0U
        ? AutoSelectPieceLength(total_bytes)
        : std::clamp(opts.piece_length, 16384U, 16U * 1024U * 1024U);
    if (opts.version != TorrentVersion::V1) {
        piece_len = std::max<std::uint32_t>(16384U, std::bit_ceil(piece_len));
    }

    const bool build_v1 = (opts.version != TorrentVersion::V2);
    const bool build_v2 = (opts.version != TorrentVersion::V1);

    std::size_t last_nonempty_idx = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i].length > 0U) {
            last_nonempty_idx = i;
        }
    }

    std::string pieces_concat;
    if (build_v1) {
        pieces_concat.reserve(static_cast<std::size_t>((total_bytes + piece_len - 1U) / piece_len) * 20U);
    }

    Sha1 sha1;
    std::uint32_t v1_piece_fill = 0;
    std::uint64_t bytes_done = 0;
    std::vector<std::byte> io_buf(kMerkleBlockSize);
    std::vector<std::byte> zero_buf(4096U, std::byte{0});

    if (progress_cb) {
        progress_cb(0U, total_bytes);
    }

    struct V1OutputFile {
        std::vector<std::string> path_parts;
        std::uint64_t length{0};
        bool is_pad{false};
    };
    std::vector<V1OutputFile> v1_files;

    for (std::size_t fidx = 0; fidx < files.size(); ++fidx) {
        auto& file = files[fidx];
        if (is_dir && build_v1) {
            v1_files.push_back(V1OutputFile{file.path_parts, file.length, false});
        }
        if (file.length == 0U) {
            continue;
        }
        std::ifstream in(file.disk_path, std::ios::binary);
        if (!in) {
            return MakeError(ErrorCode::IoError, "Failed to open source file for hashing");
        }

        std::vector<Sha256Hash> cur_piece_blocks;
        std::uint32_t v2_piece_fill = 0;
        std::uint64_t remaining = file.length;

        while (remaining > 0U) {
            if (stop_token.stop_requested()) {
                return MakeError(ErrorCode::Cancelled, "Torrent creation cancelled");
            }
            const std::uint32_t rem_in_piece = build_v2
                ? (piece_len - v2_piece_fill)
                : (piece_len - v1_piece_fill);
            const std::size_t to_read = static_cast<std::size_t>(
                std::min<std::uint64_t>({remaining, io_buf.size(), rem_in_piece})
            );
            in.read(reinterpret_cast<char*>(io_buf.data()), static_cast<std::streamsize>(to_read));
            const auto got = static_cast<std::size_t>(in.gcount());
            if (got != to_read) {
                return MakeError(ErrorCode::IoError, "Unexpected EOF while hashing source file");
            }
            const std::span<const std::byte> chunk(io_buf.data(), got);

            if (build_v1) {
                sha1.Update(chunk);
                v1_piece_fill += static_cast<std::uint32_t>(got);
                if (v1_piece_fill == piece_len) {
                    const auto digest = sha1.Finalize();
                    pieces_concat.append(reinterpret_cast<const char*>(digest.data()), digest.size());
                    sha1 = Sha1{};
                    v1_piece_fill = 0U;
                }
            }
            if (build_v2) {
                cur_piece_blocks.push_back(Sha256Digest(chunk));
                v2_piece_fill += static_cast<std::uint32_t>(got);
                if (v2_piece_fill == piece_len) {
                    file.piece_layer.push_back(
                        ComputePieceRootFromBlocks(cur_piece_blocks, piece_len, file.length > piece_len)
                    );
                    cur_piece_blocks.clear();
                    v2_piece_fill = 0U;
                }
            }

            remaining -= got;
            bytes_done += got;
            if (progress_cb) {
                progress_cb(bytes_done, total_bytes);
            }
        }

        if (build_v2 && !cur_piece_blocks.empty()) {
            file.piece_layer.push_back(
                ComputePieceRootFromBlocks(cur_piece_blocks, piece_len, file.length > piece_len)
            );
            cur_piece_blocks.clear();
        }
        if (build_v2) {
            file.pieces_root = ComputeFileRootFromPieceLayer(file.piece_layer, piece_len);
        }

        if (opts.version == TorrentVersion::Hybrid && is_dir && fidx < last_nonempty_idx) {
            const std::uint64_t mod = file.length % piece_len;
            if (mod != 0U) {
                const std::uint64_t pad_len = piece_len - mod;
                std::uint64_t pad_rem = pad_len;
                while (pad_rem > 0U) {
                    const std::size_t z = static_cast<std::size_t>(std::min<std::uint64_t>(pad_rem, zero_buf.size()));
                    sha1.Update(std::span<const std::byte>(zero_buf.data(), z));
                    v1_piece_fill += static_cast<std::uint32_t>(z);
                    if (v1_piece_fill == piece_len) {
                        const auto digest = sha1.Finalize();
                        pieces_concat.append(reinterpret_cast<const char*>(digest.data()), digest.size());
                        sha1 = Sha1{};
                        v1_piece_fill = 0U;
                    }
                    pad_rem -= z;
                }
                v1_files.push_back(V1OutputFile{
                    {".pad", std::to_string(pad_len)},
                    pad_len,
                    true
                });
            }
        }
    }

    if (build_v1 && v1_piece_fill > 0U) {
        const auto digest = sha1.Finalize();
        pieces_concat.append(reinterpret_cast<const char*>(digest.data()), digest.size());
    }

    std::string root_name = opts.source_path.filename().string();
    if (root_name.empty()) {
        root_name = "torrent";
    }

    BencodeDict info;
    info.emplace("name", BencodeValue{root_name});
    info.emplace("piece length", BencodeValue{static_cast<std::int64_t>(piece_len)});
    if (build_v1) {
        info.emplace("pieces", BencodeValue{std::move(pieces_concat)});
    }
    if (opts.is_private) {
        info.emplace("private", BencodeValue{std::int64_t{1}});
    }

    if (build_v1) {
        if (!is_dir) {
            info.emplace("length", BencodeValue{static_cast<std::int64_t>(files[0].length)});
        } else {
            BencodeList flist;
            flist.reserve(v1_files.size());
            for (const auto& f : v1_files) {
                BencodeList plist;
                plist.reserve(f.path_parts.size());
                for (const auto& part : f.path_parts) {
                    plist.emplace_back(part);
                }
                BencodeDict fd;
                if (f.is_pad) {
                    fd.emplace("attr", BencodeValue{std::string("p")});
                }
                fd.emplace("length", BencodeValue{static_cast<std::int64_t>(f.length)});
                fd.emplace("path", BencodeValue{std::move(plist)});
                flist.emplace_back(std::move(fd));
            }
            info.emplace("files", BencodeValue{std::move(flist)});
        }
    }

    BencodeDict piece_layers_dict;
    if (build_v2) {
        info.emplace("meta version", BencodeValue{std::int64_t{2}});
        BencodeDict file_tree;
        if (!is_dir) {
            InsertIntoFileTree(file_tree, {root_name}, files[0].length, files[0].pieces_root);
        } else {
            for (const auto& f : files) {
                InsertIntoFileTree(file_tree, f.path_parts, f.length, f.pieces_root);
            }
        }
        info.emplace("file tree", BencodeValue{std::move(file_tree)});

        for (const auto& f : files) {
            if (f.length > piece_len && !f.piece_layer.empty()) {
                std::string raw_layer;
                raw_layer.reserve(f.piece_layer.size() * 32U);
                for (const auto& h : f.piece_layer) {
                    raw_layer.append(reinterpret_cast<const char*>(h.data()), 32U);
                }
                piece_layers_dict.emplace(
                    std::string(reinterpret_cast<const char*>(f.pieces_root.data()), 32U),
                    BencodeValue{std::move(raw_layer)}
                );
            }
        }
    }

    BencodeDict root;
    if (!piece_layers_dict.empty()) {
        root.emplace("piece layers", BencodeValue{std::move(piece_layers_dict)});
    }
    if (!opts.tracker_tiers.empty() && !opts.tracker_tiers[0].empty()) {
        root.emplace("announce", BencodeValue{opts.tracker_tiers[0][0]});
    }
    if (!opts.tracker_tiers.empty()) {
        BencodeList alist;
        for (const auto& tier : opts.tracker_tiers) {
            if (tier.empty()) {
                continue;
            }
            BencodeList tl;
            for (const auto& url : tier) {
                if (!url.empty()) {
                    tl.emplace_back(url);
                }
            }
            if (!tl.empty()) {
                alist.emplace_back(std::move(tl));
            }
        }
        if (!alist.empty()) {
            root.emplace("announce-list", BencodeValue{std::move(alist)});
        }
    }
    if (!opts.comment.empty()) {
        root.emplace("comment", BencodeValue{opts.comment});
    }
    if (!opts.web_seeds.empty()) {
        if (opts.web_seeds.size() == 1U) {
            root.emplace("url-list", BencodeValue{opts.web_seeds[0]});
        } else {
            BencodeList wlist;
            for (const auto& ws : opts.web_seeds) {
                if (!ws.empty()) {
                    wlist.emplace_back(ws);
                }
            }
            if (!wlist.empty()) {
                root.emplace("url-list", BencodeValue{std::move(wlist)});
            }
        }
    }
    if (!opts.created_by.empty()) {
        root.emplace("created by", BencodeValue{opts.created_by});
    }
    const auto unix_now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
    root.emplace("creation date", BencodeValue{static_cast<std::int64_t>(unix_now)});
    root.emplace("info", BencodeValue{std::move(info)});

    return EncodeBencode(BencodeValue{std::move(root)});
}

} // namespace harbour
