#include "torrent/torrent_creator.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

struct SourceFileEntry {
    std::filesystem::path disk_path;
    std::vector<std::string> path_parts;
    std::uint64_t length{0};
};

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
            .length = sz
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
                .length = sz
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

    const std::uint32_t piece_len = opts.piece_length == 0U
        ? AutoSelectPieceLength(total_bytes)
        : std::clamp(opts.piece_length, 16384U, 16U * 1024U * 1024U);

    std::string pieces_concat;
    pieces_concat.reserve(static_cast<std::size_t>((total_bytes + piece_len - 1U) / piece_len) * 20U);

    Sha1 sha;
    std::uint32_t piece_fill = 0;
    std::uint64_t bytes_done = 0;
    std::vector<std::byte> io_buf(65536U);

    if (progress_cb) {
        progress_cb(0U, total_bytes);
    }

    for (const auto& file : files) {
        if (file.length == 0U) {
            continue;
        }
        std::ifstream in(file.disk_path, std::ios::binary);
        if (!in) {
            return MakeError(ErrorCode::IoError, "Failed to open source file for hashing");
        }
        std::uint64_t remaining = file.length;
        while (remaining > 0U) {
            if (stop_token.stop_requested()) {
                return MakeError(ErrorCode::Cancelled, "Torrent creation cancelled");
            }
            const std::uint32_t to_piece_end = piece_len - piece_fill;
            const std::size_t to_read = static_cast<std::size_t>(
                std::min<std::uint64_t>({remaining, io_buf.size(), to_piece_end})
            );
            in.read(reinterpret_cast<char*>(io_buf.data()), static_cast<std::streamsize>(to_read));
            const auto got = static_cast<std::size_t>(in.gcount());
            if (got != to_read) {
                return MakeError(ErrorCode::IoError, "Unexpected EOF while hashing source file");
            }
            sha.Update(std::span<const std::byte>(io_buf.data(), got));
            piece_fill += static_cast<std::uint32_t>(got);
            remaining -= got;
            bytes_done += got;

            if (piece_fill == piece_len) {
                const auto digest = sha.Finalize();
                pieces_concat.append(reinterpret_cast<const char*>(digest.data()), digest.size());
                sha = Sha1{};
                piece_fill = 0U;
            }
            if (progress_cb) {
                progress_cb(bytes_done, total_bytes);
            }
        }
    }

    if (piece_fill > 0U) {
        const auto digest = sha.Finalize();
        pieces_concat.append(reinterpret_cast<const char*>(digest.data()), digest.size());
    }

    std::string root_name = opts.source_path.filename().string();
    if (root_name.empty()) {
        root_name = "torrent";
    }

    BencodeDict info;
    info.emplace("name", BencodeValue{root_name});
    info.emplace("piece length", BencodeValue{static_cast<std::int64_t>(piece_len)});
    info.emplace("pieces", BencodeValue{std::move(pieces_concat)});
    if (opts.is_private) {
        info.emplace("private", BencodeValue{std::int64_t{1}});
    }

    if (!is_dir) {
        info.emplace("length", BencodeValue{static_cast<std::int64_t>(files[0].length)});
    } else {
        BencodeList flist;
        flist.reserve(files.size());
        for (const auto& f : files) {
            BencodeList plist;
            plist.reserve(f.path_parts.size());
            for (const auto& part : f.path_parts) {
                plist.emplace_back(part);
            }
            BencodeDict fd;
            fd.emplace("length", BencodeValue{static_cast<std::int64_t>(f.length)});
            fd.emplace("path", BencodeValue{std::move(plist)});
            flist.emplace_back(std::move(fd));
        }
        info.emplace("files", BencodeValue{std::move(flist)});
    }

    BencodeDict root;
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
