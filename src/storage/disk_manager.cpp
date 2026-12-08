#include "storage/disk_manager.hpp"

#include <algorithm>
#include <cstring>

#include "crypto/sha1.hpp"

namespace harbour {

DiskManager::DiskManager(
    std::size_t /*io_threads*/,
    std::size_t cache_bytes_per_torrent,
    WakeCallback wake_callback
)
    : cache_bytes_per_torrent_(cache_bytes_per_torrent),
      wake_callback_(std::move(wake_callback)),
      pool_(1U) {}

DiskManager::~DiskManager() noexcept {
    pool_.Shutdown();
}

Result<void> DiskManager::RegisterTorrent(
    TorrentId id,
    TorrentMeta meta,
    std::filesystem::path save_path,
    std::vector<FilePriority> priorities
) {
    if (priorities.empty()) {
        priorities.assign(meta.files.size(), FilePriority::Normal);
    }
    auto st = std::make_shared<TorrentStorage>(
        std::move(meta),
        std::move(save_path),
        std::move(priorities),
        cache_bytes_per_torrent_
    );
    std::scoped_lock lock(registry_mutex_);
    torrents_.insert_or_assign(id, std::move(st));
    return {};
}

void DiskManager::UpdatePriorities(TorrentId id, std::vector<FilePriority> priorities) {
    pool_.Enqueue([this, id, prios = std::move(priorities)]() mutable {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (st) {
            st->priorities = std::move(prios);
        }
    });
}

void DiskManager::UnregisterTorrent(TorrentId id) {
    std::shared_ptr<TorrentStorage> removed;
    {
        std::scoped_lock lock(registry_mutex_);
        if (auto it = torrents_.find(id); it != torrents_.end()) {
            removed = std::move(it->second);
            torrents_.erase(it);
        }
    }
    if (removed) {
        auto fut = pool_.Enqueue([removed]() {
            removed->cache.ClearAll();
            removed->files.clear();
            removed->parts_file.reset();
        });
        fut.wait();
    }
}

void DiskManager::ClearPieceCache(TorrentId id, std::uint32_t piece) {
    auto fut = pool_.Enqueue([this, id, piece]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (st) {
            st->cache.ClearPiece(piece);
        }
    });
    fut.wait();
}

Result<void> DiskManager::WriteRangeToStorage(
    TorrentStorage& st,
    std::uint32_t piece,
    std::uint32_t offset,
    std::span<const std::byte> data
) {
    const auto slices = st.mapper.MapPieceRange(piece, offset, static_cast<std::uint32_t>(data.size()));
    std::size_t cursor = 0;

    for (const auto& s : slices) {
        const auto chunk = data.subspan(cursor, static_cast<std::size_t>(s.length));
        cursor += static_cast<std::size_t>(s.length);

        const FilePriority prio = s.file_index < st.priorities.size()
            ? st.priorities[s.file_index]
            : FilePriority::Normal;

        if (prio == FilePriority::Skip) {
            if (!st.parts_file.has_value()) {
                const auto parts_path =
                    st.save_path / ".harbour_parts" / (st.mapper.Meta().InfoHashHex() + ".parts");
                auto pf = NativeFile::OpenReadWrite(parts_path, true);
                if (!pf) {
                    return std::unexpected(pf.error());
                }
                (void)pf->EnableSparse();
                st.parts_file = std::move(*pf);
            }
            const std::uint64_t global_off =
                st.mapper.Meta().files[s.file_index].offset + s.file_offset;
            auto wr = st.parts_file->WriteAt(global_off, chunk);
            if (!wr) {
                return std::unexpected(wr.error());
            }
        } else {
            if (!st.files[s.file_index].has_value()) {
                const auto full_path =
                    st.save_path / st.mapper.Meta().files[s.file_index].relative_path;
                auto f = NativeFile::OpenReadWrite(full_path, true);
                if (!f) {
                    return std::unexpected(f.error());
                }
                (void)f->EnableSparse();
                if (auto sl = f->SetLength(st.mapper.Meta().files[s.file_index].length); !sl) {
                    return std::unexpected(sl.error());
                }
                st.files[s.file_index] = std::move(*f);
            }
            auto wr = st.files[s.file_index]->WriteAt(s.file_offset, chunk);
            if (!wr) {
                return std::unexpected(wr.error());
            }
        }
    }
    return {};
}

Result<std::vector<std::byte>> DiskManager::ReadRangeFromStorage(
    TorrentStorage& st,
    std::uint32_t piece,
    std::uint32_t offset,
    std::uint32_t length,
    bool read_only_existing
) {
    std::vector<std::byte> out(length, std::byte{0});
    const auto slices = st.mapper.MapPieceRange(piece, offset, length);
    std::size_t cursor = 0;

    for (const auto& s : slices) {
        const auto dst = std::span<std::byte>(out.data() + cursor, static_cast<std::size_t>(s.length));
        cursor += static_cast<std::size_t>(s.length);

        const FilePriority prio = s.file_index < st.priorities.size()
            ? st.priorities[s.file_index]
            : FilePriority::Normal;

        if (prio == FilePriority::Skip) {
            if (!st.parts_file.has_value()) {
                const auto parts_path =
                    st.save_path / ".harbour_parts" / (st.mapper.Meta().InfoHashHex() + ".parts");
                if (std::filesystem::exists(parts_path)) {
                    auto pf = NativeFile::OpenReadOnly(parts_path);
                    if (pf) {
                        st.parts_file = std::move(*pf);
                    }
                }
            }
            if (!st.parts_file.has_value()) {
                return MakeError(ErrorCode::NotFound, "Missing boundary part data");
            }
            const std::uint64_t global_off =
                st.mapper.Meta().files[s.file_index].offset + s.file_offset;
            auto rd = st.parts_file->ReadAt(global_off, dst);
            if (!rd || *rd != dst.size()) {
                return MakeError(ErrorCode::IoError, "Short read from boundary parts file");
            }
        } else {
            if (!st.files[s.file_index].has_value()) {
                const auto full_path =
                    st.save_path / st.mapper.Meta().files[s.file_index].relative_path;
                if (read_only_existing && !std::filesystem::exists(full_path)) {
                    return MakeError(ErrorCode::NotFound, "File does not exist on disk");
                }
                auto f = read_only_existing
                    ? NativeFile::OpenReadOnly(full_path)
                    : NativeFile::OpenReadWrite(full_path, false);
                if (!f) {
                    return std::unexpected(f.error());
                }
                st.files[s.file_index] = std::move(*f);
            }
            auto rd = st.files[s.file_index]->ReadAt(s.file_offset, dst);
            if (!rd || *rd != dst.size()) {
                return MakeError(ErrorCode::IoError, "Short read from torrent file");
            }
        }
    }
    return out;
}

Result<std::vector<std::byte>> DiskManager::AssemblePiece(
    TorrentStorage& st,
    std::uint32_t piece,
    bool read_only_existing
) {
    const std::uint32_t p_size = st.mapper.Meta().PieceSize(piece);
    if (p_size == 0U) {
        return MakeError(ErrorCode::OutOfRange, "Invalid piece index");
    }

    // Flush dirty blocks for this piece first so storage reflects latest cached bytes
    const auto dirty = st.cache.TakePieceDirty(piece);
    for (const auto& blk : dirty) {
        if (auto wr = WriteRangeToStorage(st, blk.piece, blk.offset, blk.data); !wr) {
            return std::unexpected(wr.error());
        }
    }
    return ReadRangeFromStorage(st, piece, 0U, p_size, read_only_existing);
}

void DiskManager::AsyncWriteBlock(
    TorrentId id,
    std::uint32_t piece,
    std::uint32_t offset,
    std::vector<std::byte> data
) {
    pool_.Enqueue([this, id, piece, offset, buf = std::move(data)]() mutable {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            return;
        }

        std::optional<Error> err;
        auto evicted = st->cache.Put(piece, offset, std::move(buf), true);
        for (const auto& blk : evicted) {
            if (auto wr = WriteRangeToStorage(*st, blk.piece, blk.offset, blk.data); !wr && !err) {
                err = wr.error();
            }
        }
        PushCompletion(DiskWriteResult{id, piece, offset, std::move(err)});
    });
}

void DiskManager::AsyncReadBlock(
    TorrentId id,
    std::uint32_t piece,
    std::uint32_t offset,
    std::uint32_t length,
    std::uint64_t request_tag
) {
    pool_.Enqueue([this, id, piece, offset, length, request_tag]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            PushCompletion(DiskReadResult{
                id,
                piece,
                offset,
                request_tag,
                MakeError(ErrorCode::NotFound, "Torrent not registered")
            });
            return;
        }

        if (auto cached = st->cache.Get(piece, offset); cached.has_value() && cached->size() == length) {
            PushCompletion(DiskReadResult{id, piece, offset, request_tag, std::move(*cached)});
            return;
        }

        auto res = ReadRangeFromStorage(*st, piece, offset, length, true);
        if (res.has_value()) {
            (void)st->cache.Put(piece, offset, *res, false);
        }
        PushCompletion(DiskReadResult{id, piece, offset, request_tag, std::move(res)});
    });
}

void DiskManager::AsyncVerifyPiece(TorrentId id, std::uint32_t piece) {
    pool_.Enqueue([this, id, piece]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            return;
        }
        if (piece >= st->mapper.Meta().PieceCount()) {
            PushCompletion(DiskVerifyResult{
                id,
                piece,
                false,
                Error(ErrorCode::OutOfRange, "Piece index out of range")
            });
            return;
        }

        auto piece_bytes = AssemblePiece(*st, piece, false);
        if (!piece_bytes) {
            PushCompletion(DiskVerifyResult{id, piece, false, piece_bytes.error()});
            return;
        }
        const auto digest = Sha1Digest(*piece_bytes);
        const bool ok = (digest == st->mapper.Meta().piece_hashes[piece]);
        if (!ok) {
            st->cache.ClearPiece(piece);
        }
        PushCompletion(DiskVerifyResult{id, piece, ok, std::nullopt});
    });
}

void DiskManager::AsyncCheckExistingData(TorrentId id) {
    pool_.Enqueue([this, id]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            return;
        }

        const auto dirty = st->cache.DrainDirty();
        for (const auto& blk : dirty) {
            (void)WriteRangeToStorage(*st, blk.piece, blk.offset, blk.data);
        }

        const std::uint32_t count = st->mapper.Meta().PieceCount();
        std::vector<bool> have(count, false);
        for (std::uint32_t p = 0; p < count; ++p) {
            auto bytes = AssemblePiece(*st, p, true);
            if (bytes.has_value() && Sha1Digest(*bytes) == st->mapper.Meta().piece_hashes[p]) {
                have[p] = true;
            }
        }
        PushCompletion(DiskCheckResult{id, std::move(have)});
    });
}

void DiskManager::AsyncFlushTorrent(TorrentId id) {
    pool_.Enqueue([this, id]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            return;
        }

        std::optional<Error> err;
        const auto dirty = st->cache.DrainDirty();
        for (const auto& blk : dirty) {
            if (auto wr = WriteRangeToStorage(*st, blk.piece, blk.offset, blk.data); !wr && !err) {
                err = wr.error();
            }
        }
        for (auto& f : st->files) {
            if (f.has_value()) {
                if (auto fl = f->Flush(); !fl && !err) {
                    err = fl.error();
                }
            }
        }
        if (st->parts_file.has_value()) {
            if (auto fl = st->parts_file->Flush(); !fl && !err) {
                err = fl.error();
            }
        }
        PushCompletion(DiskFlushResult{id, std::move(err)});
    });
}

void DiskManager::AsyncMoveTorrent(TorrentId id, std::filesystem::path new_save_path) {
    pool_.Enqueue([this, id, dst_root = std::move(new_save_path)]() mutable {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            return;
        }

        const auto dirty = st->cache.DrainDirty();
        for (const auto& blk : dirty) {
            if (auto wr = WriteRangeToStorage(*st, blk.piece, blk.offset, blk.data); !wr) {
                PushCompletion(DiskMoveResult{id, std::move(dst_root), wr.error()});
                return;
            }
        }

        for (auto& f : st->files) {
            if (f.has_value()) {
                (void)f->Flush();
                f.reset();
            }
        }
        if (st->parts_file.has_value()) {
            (void)st->parts_file->Flush();
            st->parts_file.reset();
        }

        const std::filesystem::path old_root = st->save_path;
        struct MoveItem {
            std::filesystem::path src;
            std::filesystem::path dst;
            bool copied{false};
        };
        std::vector<MoveItem> items;
        std::error_code ec;

        for (const auto& f : st->mapper.Meta().files) {
            const std::filesystem::path src = old_root / f.relative_path;
            if (std::filesystem::exists(src, ec)) {
                items.push_back(MoveItem{src, dst_root / f.relative_path, false});
            }
        }
        const std::filesystem::path parts_rel =
            std::filesystem::path(".harbour_parts") / (st->mapper.Meta().InfoHashHex() + ".parts");
        if (std::filesystem::exists(old_root / parts_rel, ec)) {
            items.push_back(MoveItem{old_root / parts_rel, dst_root / parts_rel, false});
        }

        std::vector<MoveItem> moved;
        moved.reserve(items.size());
        for (auto& item : items) {
            std::filesystem::create_directories(item.dst.parent_path(), ec);
            if (ec) {
                PushCompletion(DiskMoveResult{
                    id, std::move(dst_root), Error{ErrorCode::IoError, ec.message()}
                });
                return;
            }
            std::filesystem::rename(item.src, item.dst, ec);
            if (!ec) {
                moved.push_back(item);
                continue;
            }
            std::error_code copy_ec;
            std::filesystem::copy_file(
                item.src, item.dst, std::filesystem::copy_options::overwrite_existing, copy_ec
            );
            if (copy_ec) {
                for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
                    std::error_code rb_ec;
                    if (it->copied) {
                        std::filesystem::remove(it->dst, rb_ec);
                    } else {
                        std::filesystem::rename(it->dst, it->src, rb_ec);
                    }
                }
                PushCompletion(DiskMoveResult{
                    id, std::move(dst_root), Error{ErrorCode::IoError, copy_ec.message()}
                });
                return;
            }
            std::error_code rm_ec;
            std::filesystem::remove(item.src, rm_ec);
            item.copied = true;
            moved.push_back(item);
        }

        std::error_code clean_ec;
        for (const auto& item : moved) {
            std::filesystem::path cur = item.src.parent_path();
            while (cur != old_root && cur.string().size() > old_root.string().size()) {
                if (!std::filesystem::is_empty(cur, clean_ec) || clean_ec) {
                    break;
                }
                std::filesystem::remove(cur, clean_ec);
                cur = cur.parent_path();
            }
        }

        st->save_path = dst_root;
        PushCompletion(DiskMoveResult{id, std::move(dst_root), std::nullopt});
    });
}

void DiskManager::PushCompletion(DiskCompletion completion) {
    {
        std::scoped_lock lock(completion_mutex_);
        completions_.push_back(std::move(completion));
    }
    if (wake_callback_) {
        wake_callback_();
    }
}

std::vector<DiskCompletion> DiskManager::PopCompletions() {
    std::scoped_lock lock(completion_mutex_);
    std::vector<DiskCompletion> out;
    out.swap(completions_);
    return out;
}

} // namespace harbour
