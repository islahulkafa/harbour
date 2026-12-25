#include "storage/disk_manager.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstring>

#include "crypto/merkle_tree.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

constexpr std::uint32_t kDiskBlockSize = 16384U;
constexpr std::uint32_t kReadAheadBytes = 128U * 1024U;

struct PieceVerifySpec {
    enum class Kind : std::uint8_t { None, V1, V2 };

    Kind kind{Kind::None};
    std::uint32_t piece_length{0};
    std::size_t real_len{0};
    bool pad_to_piece_length{false};
    Sha1Hash expected_v1{};
    Sha256Hash expected_v2{};
};

[[nodiscard]] PieceVerifySpec BuildPieceVerifySpec(const TorrentMeta& meta, std::uint32_t piece,
                                                   std::size_t piece_bytes_len) {
    PieceVerifySpec spec;
    spec.piece_length = meta.piece_length;
    spec.real_len = piece_bytes_len;
    if (meta.HasV2()) {
        if (const auto fidx = meta.FileIndexForPiece(piece);
            fidx.has_value() && meta.files[*fidx].pieces_root.has_value()) {
            const auto& file = meta.files[*fidx];
            const std::uint32_t local_piece = piece - file.first_piece;
            const std::uint64_t file_rem =
                file.length - static_cast<std::uint64_t>(local_piece) * meta.piece_length;
            spec.real_len =
                static_cast<std::size_t>(std::min<std::uint64_t>(piece_bytes_len, file_rem));

            std::optional<Sha256Hash> expected_root;
            if (file.length <= meta.piece_length) {
                expected_root = *file.pieces_root;
            } else if (const auto pl_it = meta.piece_layers.find(*file.pieces_root);
                       pl_it != meta.piece_layers.end() && local_piece < pl_it->second.size()) {
                expected_root = pl_it->second[local_piece];
            }
            if (expected_root.has_value()) {
                spec.kind = PieceVerifySpec::Kind::V2;
                spec.pad_to_piece_length = (file.length > meta.piece_length);
                spec.expected_v2 = *expected_root;
                return spec;
            }
        }
    }
    if (piece < meta.piece_hashes.size()) {
        spec.kind = PieceVerifySpec::Kind::V1;
        spec.expected_v1 = meta.piece_hashes[piece];
    }
    return spec;
}

[[nodiscard]] bool VerifyPieceWithSpec(const PieceVerifySpec& spec,
                                       std::span<const std::byte> piece_bytes,
                                       std::vector<Sha256Hash>* out_block_hashes) {
    if (spec.kind == PieceVerifySpec::Kind::V2) {
        const auto real_span = piece_bytes.subspan(0, std::min(spec.real_len, piece_bytes.size()));
        auto blocks = ComputeBlockHashes(real_span);
        const bool ok = ComputePieceRootFromBlocks(blocks, spec.piece_length,
                                                   spec.pad_to_piece_length) == spec.expected_v2;
        if (!ok && out_block_hashes != nullptr) {
            *out_block_hashes = std::move(blocks);
        }
        return ok;
    }
    if (spec.kind == PieceVerifySpec::Kind::V1) {
        return Sha1Digest(piece_bytes) == spec.expected_v1;
    }
    return false;
}

} // namespace

DiskManager::DiskManager(std::size_t io_threads, std::size_t cache_bytes_per_torrent,
                         WakeCallback wake_callback)
    : cache_bytes_per_torrent_(cache_bytes_per_torrent), wake_callback_(std::move(wake_callback)),
      pool_(1U), hash_pool_(std::clamp<std::size_t>(io_threads, 2U, 8U)) {}

DiskManager::~DiskManager() noexcept {
    pool_.Shutdown();
    hash_pool_.Shutdown();
}

Result<void> DiskManager::RegisterTorrent(TorrentId id, TorrentMeta meta,
                                          std::filesystem::path save_path,
                                          std::vector<FilePriority> priorities,
                                          bool use_incomplete_ext, bool preallocate_files) {
    if (priorities.empty()) {
        priorities.assign(meta.files.size(), FilePriority::Normal);
    }
    auto st = std::make_shared<TorrentStorage>(std::move(meta), std::move(save_path),
                                               std::move(priorities), cache_bytes_per_torrent_,
                                               use_incomplete_ext, preallocate_files);
    {
        std::scoped_lock lock(registry_mutex_);
        torrents_.insert_or_assign(id, st);
    }
    if (preallocate_files) {
        pool_.Enqueue([this, st = std::move(st)]() mutable {
            const auto& files = st->mapper.Meta().files;
            for (std::size_t i = 0; i < files.size(); ++i) {
                const auto& f_entry = files[i];
                if (f_entry.is_pad || f_entry.length == 0U) {
                    continue;
                }
                if (i < st->priorities.size() && st->priorities[i] == FilePriority::Skip) {
                    continue;
                }
                const auto full_path = ResolvePhysicalPath(*st, i, true);
                auto f = NativeFile::OpenReadWrite(full_path, true);
                if (!f) {
                    continue;
                }
                const auto cur_sz = f->Size();
                if (!cur_sz || *cur_sz < f_entry.length) {
                    (void)f->Preallocate(f_entry.length);
                }
                st->files[i] = std::move(*f);
            }
        });
    }
    return {};
}

std::filesystem::path DiskManager::ResolvePhysicalPath(TorrentStorage& st, std::size_t file_index,
                                                       bool for_write) const {
    std::filesystem::path final_path =
        st.save_path / st.mapper.Meta().files[file_index].relative_path;
    if (!st.use_incomplete_ext ||
        (file_index < st.file_finalized.size() && st.file_finalized[file_index])) {
        return final_path;
    }
    std::error_code ec;
    if (std::filesystem::exists(final_path, ec)) {
        if (file_index < st.file_finalized.size()) {
            st.file_finalized[file_index] = true;
        }
        return final_path;
    }
    std::filesystem::path inc_path = final_path;
    inc_path += ".!hb";
    if (!for_write && !std::filesystem::exists(inc_path, ec)) {
        return final_path;
    }
    return inc_path;
}

Result<void> DiskManager::FinalizeFileLocked(TorrentStorage& st, std::size_t file_index) {
    if (file_index >= st.mapper.Meta().files.size() || st.mapper.Meta().files[file_index].is_pad) {
        return {};
    }
    if (!st.use_incomplete_ext ||
        (file_index < st.file_finalized.size() && st.file_finalized[file_index])) {
        return {};
    }
    if (st.files[file_index].has_value()) {
        (void)st.files[file_index]->Flush();
        st.files[file_index].reset();
    }
    const std::filesystem::path final_path =
        st.save_path / st.mapper.Meta().files[file_index].relative_path;
    std::filesystem::path inc_path = final_path;
    inc_path += ".!hb";
    std::error_code ec;
    if (std::filesystem::exists(inc_path, ec)) {
        std::filesystem::rename(inc_path, final_path, ec);
        if (ec) {
            return MakeError(ErrorCode::IoError, ec.message());
        }
    }
    if (file_index < st.file_finalized.size()) {
        st.file_finalized[file_index] = true;
    }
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

void DiskManager::AsyncUpdatePieceLayers(TorrentId id,
                                         std::map<Sha256Hash, std::vector<Sha256Hash>> layers) {
    pool_.Enqueue([this, id, layers = std::move(layers)]() mutable {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (st) {
            st->mapper.SetPieceLayers(std::move(layers));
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

Result<void> DiskManager::WriteRangeToStorage(TorrentStorage& st, std::uint32_t piece,
                                              std::uint32_t offset,
                                              std::span<const std::byte> data) {
    const auto slices =
        st.mapper.MapPieceRange(piece, offset, static_cast<std::uint32_t>(data.size()));
    std::size_t cursor = 0;

    for (const auto& s : slices) {
        const auto chunk = data.subspan(cursor, static_cast<std::size_t>(s.length));
        cursor += static_cast<std::size_t>(s.length);
        if (s.is_pad) {
            continue;
        }

        const FilePriority prio = s.file_index < st.priorities.size() ? st.priorities[s.file_index]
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
            write_syscalls_.fetch_add(1U, std::memory_order_relaxed);
            auto wr = st.parts_file->WriteAt(global_off, chunk);
            if (!wr) {
                return std::unexpected(wr.error());
            }
        } else {
            if (!st.files[s.file_index].has_value()) {
                const auto full_path = ResolvePhysicalPath(st, s.file_index, true);
                auto f = NativeFile::OpenReadWrite(full_path, true);
                if (!f) {
                    return std::unexpected(f.error());
                }
                if (st.preallocate_files) {
                    if (auto pr = f->Preallocate(st.mapper.Meta().files[s.file_index].length);
                        !pr) {
                        return std::unexpected(pr.error());
                    }
                } else {
                    (void)f->EnableSparse();
                    if (auto sl = f->SetLength(st.mapper.Meta().files[s.file_index].length); !sl) {
                        return std::unexpected(sl.error());
                    }
                }
                st.files[s.file_index] = std::move(*f);
            }
            write_syscalls_.fetch_add(1U, std::memory_order_relaxed);
            auto wr = st.files[s.file_index]->WriteAt(s.file_offset, chunk);
            if (!wr) {
                return std::unexpected(wr.error());
            }
        }
    }
    return {};
}

Result<void> DiskManager::FlushBlocksCoalesced(TorrentStorage& st,
                                               std::vector<CachedBlock> blocks) {
    if (blocks.empty()) {
        return {};
    }
    const auto spans = CoalesceBlockRuns(std::move(blocks));
    std::optional<Error> first_err;
    for (const auto& span : spans) {
        if (auto wr = WriteRangeToStorage(st, span.piece, span.offset, span.data); !wr) {
            if (!first_err) {
                first_err = wr.error();
            }
        } else {
            coalesced_blocks_written_.fetch_add(span.block_count, std::memory_order_relaxed);
        }
    }
    if (first_err) {
        return std::unexpected(*first_err);
    }
    return {};
}

Result<std::vector<std::byte>>
DiskManager::ReadRangeFromStorage(TorrentStorage& st, std::uint32_t piece, std::uint32_t offset,
                                  std::uint32_t length, bool read_only_existing) {
    std::vector<std::byte> out(length, std::byte{0});
    const auto slices = st.mapper.MapPieceRange(piece, offset, length);
    std::size_t cursor = 0;

    for (const auto& s : slices) {
        const auto dst =
            std::span<std::byte>(out.data() + cursor, static_cast<std::size_t>(s.length));
        cursor += static_cast<std::size_t>(s.length);
        if (s.is_pad) {
            continue;
        }

        const FilePriority prio = s.file_index < st.priorities.size() ? st.priorities[s.file_index]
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
            read_syscalls_.fetch_add(1U, std::memory_order_relaxed);
            auto rd = st.parts_file->ReadAt(global_off, dst);
            if (!rd || *rd != dst.size()) {
                return MakeError(ErrorCode::IoError, "Short read from boundary parts file");
            }
        } else {
            if (!st.files[s.file_index].has_value()) {
                const auto full_path = ResolvePhysicalPath(st, s.file_index, false);
                if (read_only_existing && !std::filesystem::exists(full_path)) {
                    return MakeError(ErrorCode::NotFound, "File does not exist on disk");
                }
                auto f = read_only_existing ? NativeFile::OpenReadOnly(full_path)
                                            : NativeFile::OpenReadWrite(full_path, false);
                if (!f) {
                    return std::unexpected(f.error());
                }
                st.files[s.file_index] = std::move(*f);
            }
            read_syscalls_.fetch_add(1U, std::memory_order_relaxed);
            auto rd = st.files[s.file_index]->ReadAt(s.file_offset, dst);
            if (!rd || *rd != dst.size()) {
                return MakeError(ErrorCode::IoError, "Short read from torrent file");
            }
        }
    }
    return out;
}

Result<std::vector<std::byte>> DiskManager::AssemblePiece(TorrentStorage& st, std::uint32_t piece,
                                                          bool read_only_existing) {
    const std::uint32_t p_size = st.mapper.Meta().PieceSize(piece);
    if (p_size == 0U) {
        return MakeError(ErrorCode::OutOfRange, "Invalid piece index");
    }

    if (auto wr = FlushBlocksCoalesced(st, st.cache.TakePieceDirty(piece)); !wr) {
        return std::unexpected(wr.error());
    }

    const auto cached_blocks = st.cache.CollectPieceBlocks(piece);
    if (!cached_blocks.empty()) {
        std::vector<std::byte> out(p_size);
        std::uint32_t cursor = 0U;
        for (const auto& blk : cached_blocks) {
            if (blk.offset > cursor || !blk.data || blk.data->empty()) {
                break;
            }
            const std::uint64_t blk_end = static_cast<std::uint64_t>(blk.offset) + blk.data->size();
            if (blk_end <= cursor) {
                continue;
            }
            const std::size_t skip = static_cast<std::size_t>(cursor - blk.offset);
            const std::size_t avail = blk.data->size() - skip;
            const std::size_t copy_len =
                std::min<std::size_t>(avail, static_cast<std::size_t>(p_size - cursor));
            std::copy_n(blk.data->begin() + static_cast<std::ptrdiff_t>(skip), copy_len,
                        out.begin() + static_cast<std::ptrdiff_t>(cursor));
            cursor += static_cast<std::uint32_t>(copy_len);
            if (cursor == p_size) {
                zero_readback_verifies_.fetch_add(1U, std::memory_order_relaxed);
                return out;
            }
        }
    }

    disk_readback_verifies_.fetch_add(1U, std::memory_order_relaxed);
    return ReadRangeFromStorage(st, piece, 0U, p_size, read_only_existing);
}

void DiskManager::AsyncWriteBlock(TorrentId id, std::uint32_t piece, std::uint32_t offset,
                                  std::vector<std::byte> data) {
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
        if (auto wr = FlushBlocksCoalesced(*st, std::move(evicted)); !wr) {
            err = wr.error();
        }
        PushCompletion(DiskWriteResult{id, piece, offset, std::move(err)});
    });
}

void DiskManager::AsyncReadBlock(TorrentId id, std::uint32_t piece, std::uint32_t offset,
                                 std::uint32_t length, std::uint64_t request_tag) {
    pool_.Enqueue([this, id, piece, offset, length, request_tag]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            PushCompletion(
                DiskReadResult{id, piece, offset, request_tag,
                               MakeError(ErrorCode::NotFound, "Torrent not registered")});
            return;
        }

        if (auto cached = st->cache.Get(piece, offset);
            cached.has_value() && *cached && (*cached)->size() == length) {
            cache_hits_.fetch_add(1U, std::memory_order_relaxed);
            PushCompletion(DiskReadResult{id, piece, offset, request_tag, **cached});
            return;
        }

        cache_misses_.fetch_add(1U, std::memory_order_relaxed);
        const std::uint32_t p_size = st->mapper.Meta().PieceSize(piece);
        if (p_size == 0U || offset >= p_size || length == 0U ||
            static_cast<std::uint64_t>(offset) + length > p_size) {
            PushCompletion(
                DiskReadResult{id, piece, offset, request_tag,
                               MakeError(ErrorCode::OutOfRange, "Read range out of piece bounds")});
            return;
        }

        const std::uint32_t fetch_len = std::min<std::uint32_t>(
            p_size - offset, std::max<std::uint32_t>(length, kReadAheadBytes));
        auto res = ReadRangeFromStorage(*st, piece, offset, fetch_len, true);
        if (!res.has_value() && fetch_len > length) {
            res = ReadRangeFromStorage(*st, piece, offset, length, true);
        }
        if (!res.has_value()) {
            PushCompletion(DiskReadResult{id, piece, offset, request_tag, std::move(res)});
            return;
        }

        if (res->size() == length) {
            auto shared = std::make_shared<const std::vector<std::byte>>(std::move(*res));
            auto evicted = st->cache.Put(piece, offset, shared, false);
            (void)FlushBlocksCoalesced(*st, std::move(evicted));
            PushCompletion(DiskReadResult{id, piece, offset, request_tag, *shared});
            return;
        }

        std::vector<std::byte> requested(res->begin(),
                                         res->begin() + static_cast<std::ptrdiff_t>(length));
        std::size_t pos = 0U;
        std::uint64_t prefetched = 0U;
        while (pos < res->size()) {
            const std::uint32_t chunk_len = static_cast<std::uint32_t>(
                std::min<std::size_t>(kDiskBlockSize, res->size() - pos));
            std::vector<std::byte> chunk(res->begin() + static_cast<std::ptrdiff_t>(pos),
                                         res->begin() +
                                             static_cast<std::ptrdiff_t>(pos + chunk_len));
            auto evicted = st->cache.Put(piece, offset + static_cast<std::uint32_t>(pos),
                                         std::move(chunk), false);
            (void)FlushBlocksCoalesced(*st, std::move(evicted));
            if (pos > 0U) {
                ++prefetched;
            }
            pos += chunk_len;
        }
        if (prefetched > 0U) {
            read_ahead_blocks_.fetch_add(prefetched, std::memory_order_relaxed);
        }
        PushCompletion(DiskReadResult{id, piece, offset, request_tag, std::move(requested)});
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
                id, piece, false, Error(ErrorCode::OutOfRange, "Piece index out of range"), {}});
            return;
        }

        auto piece_bytes = AssemblePiece(*st, piece, false);
        if (!piece_bytes) {
            PushCompletion(DiskVerifyResult{id, piece, false, piece_bytes.error(), {}});
            return;
        }
        const PieceVerifySpec spec =
            BuildPieceVerifySpec(st->mapper.Meta(), piece, piece_bytes->size());
        hash_pool_.Enqueue([this, id, piece, st = std::move(st), spec,
                            bytes = std::move(*piece_bytes)]() mutable {
            std::vector<Sha256Hash> block_hashes;
            const bool ok = VerifyPieceWithSpec(spec, bytes, &block_hashes);
            if (!ok) {
                pool_.Enqueue([st = std::move(st), piece]() { st->cache.ClearPiece(piece); });
            }
            PushCompletion(DiskVerifyResult{id, piece, ok, std::nullopt, std::move(block_hashes)});
        });
    });
}

void DiskManager::AsyncComputePieceBlockHashes(TorrentId id, std::uint32_t piece,
                                               std::uint64_t request_tag) {
    pool_.Enqueue([this, id, piece, request_tag]() {
        std::shared_ptr<TorrentStorage> st;
        {
            std::scoped_lock lock(registry_mutex_);
            if (auto it = torrents_.find(id); it != torrents_.end()) {
                st = it->second;
            }
        }
        if (!st) {
            PushCompletion(DiskBlockHashesResult{
                id, piece, request_tag, MakeError(ErrorCode::NotFound, "Torrent not registered")});
            return;
        }
        auto bytes = AssemblePiece(*st, piece, true);
        if (!bytes) {
            PushCompletion(
                DiskBlockHashesResult{id, piece, request_tag, std::unexpected(bytes.error())});
            return;
        }
        const PieceVerifySpec spec = BuildPieceVerifySpec(st->mapper.Meta(), piece, bytes->size());
        hash_pool_.Enqueue(
            [this, id, piece, request_tag, real_len = spec.real_len, raw = std::move(*bytes)]() {
                const std::size_t len = std::min(real_len, raw.size());
                PushCompletion(DiskBlockHashesResult{
                    id, piece, request_tag,
                    ComputeBlockHashes(std::span<const std::byte>(raw.data(), len))});
            });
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

        (void)FlushBlocksCoalesced(*st, st->cache.DrainDirty());

        const std::uint32_t count = st->mapper.Meta().PieceCount();
        std::vector<std::uint8_t> passed(count, 0U);
        constexpr std::size_t kMaxInFlightHashes = 16U;
        std::mutex check_mu;
        std::condition_variable check_cv;
        std::size_t in_flight = 0U;

        for (std::uint32_t p = 0; p < count; ++p) {
            auto bytes = AssemblePiece(*st, p, true);
            if (!bytes.has_value()) {
                continue;
            }
            const PieceVerifySpec spec = BuildPieceVerifySpec(st->mapper.Meta(), p, bytes->size());
            {
                std::unique_lock lk(check_mu);
                check_cv.wait(lk, [&]() { return in_flight < kMaxInFlightHashes; });
                ++in_flight;
            }
            hash_pool_.Enqueue([&, p, spec, raw = std::move(*bytes)]() {
                if (VerifyPieceWithSpec(spec, raw, nullptr)) {
                    passed[p] = 1U;
                }
                {
                    std::scoped_lock lk(check_mu);
                    --in_flight;
                }
                check_cv.notify_all();
            });
        }
        {
            std::unique_lock lk(check_mu);
            check_cv.wait(lk, [&]() { return in_flight == 0U; });
        }

        std::vector<bool> have(count, false);
        for (std::uint32_t p = 0; p < count; ++p) {
            have[p] = (passed[p] != 0U);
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
        if (auto wr = FlushBlocksCoalesced(*st, st->cache.DrainDirty()); !wr) {
            err = wr.error();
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

        if (auto wr = FlushBlocksCoalesced(*st, st->cache.DrainDirty()); !wr) {
            PushCompletion(DiskMoveResult{id, std::move(dst_root), wr.error()});
            return;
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

        for (std::size_t i = 0; i < st->mapper.Meta().files.size(); ++i) {
            const auto& f = st->mapper.Meta().files[i];
            if (f.is_pad) {
                continue;
            }
            const std::filesystem::path final_src = old_root / f.relative_path;
            std::filesystem::path inc_src = final_src;
            inc_src += ".!hb";
            if (std::filesystem::exists(final_src, ec)) {
                items.push_back(MoveItem{final_src, dst_root / f.relative_path, false});
            } else if (std::filesystem::exists(inc_src, ec)) {
                std::filesystem::path dst_path = dst_root / f.relative_path;
                if (st->use_incomplete_ext && i < st->file_finalized.size() &&
                    !st->file_finalized[i]) {
                    dst_path += ".!hb";
                }
                items.push_back(MoveItem{inc_src, std::move(dst_path), false});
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
                PushCompletion(DiskMoveResult{id, std::move(dst_root),
                                              Error{ErrorCode::IoError, ec.message()}});
                return;
            }
            std::filesystem::rename(item.src, item.dst, ec);
            if (!ec) {
                moved.push_back(item);
                continue;
            }
            std::error_code copy_ec;
            std::filesystem::copy_file(item.src, item.dst,
                                       std::filesystem::copy_options::overwrite_existing, copy_ec);
            if (copy_ec) {
                for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
                    std::error_code rb_ec;
                    if (it->copied) {
                        std::filesystem::remove(it->dst, rb_ec);
                    } else {
                        std::filesystem::rename(it->dst, it->src, rb_ec);
                    }
                }
                PushCompletion(DiskMoveResult{id, std::move(dst_root),
                                              Error{ErrorCode::IoError, copy_ec.message()}});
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

void DiskManager::AsyncFinalizeFile(TorrentId id, std::size_t file_index) {
    pool_.Enqueue([this, id, file_index]() {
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
        if (auto wr = FlushBlocksCoalesced(*st, st->cache.DrainDirty()); !wr) {
            PushCompletion(DiskFinalizeResult{id, wr.error()});
            return;
        }
        auto fin = FinalizeFileLocked(*st, file_index);
        if (!fin) {
            PushCompletion(DiskFinalizeResult{id, fin.error()});
        }
    });
}

void DiskManager::AsyncFinalizeTorrent(TorrentId id) {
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
        if (auto wr = FlushBlocksCoalesced(*st, st->cache.DrainDirty()); !wr) {
            PushCompletion(DiskFinalizeResult{id, wr.error()});
            return;
        }
        for (std::size_t i = 0; i < st->mapper.Meta().files.size(); ++i) {
            auto fin = FinalizeFileLocked(*st, i);
            if (!fin) {
                PushCompletion(DiskFinalizeResult{id, fin.error()});
                return;
            }
        }
        PushCompletion(DiskFinalizeResult{id, std::nullopt});
    });
}

void DiskManager::AsyncRenameFile(TorrentId id, std::size_t file_index,
                                  std::filesystem::path new_relative_path) {
    pool_.Enqueue([this, id, file_index, dst_rel = std::move(new_relative_path)]() mutable {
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
        if (file_index >= st->mapper.Meta().files.size() ||
            st->mapper.Meta().files[file_index].is_pad) {
            PushCompletion(
                DiskRenameFileResult{id, file_index, std::move(dst_rel),
                                     Error{ErrorCode::InvalidArgument, "Invalid file index"}});
            return;
        }

        if (auto wr = FlushBlocksCoalesced(*st, st->cache.DrainDirty()); !wr) {
            PushCompletion(DiskRenameFileResult{id, file_index, std::move(dst_rel), wr.error()});
            return;
        }

        if (file_index < st->files.size() && st->files[file_index].has_value()) {
            (void)st->files[file_index]->Flush();
            st->files[file_index].reset();
        }

        const std::filesystem::path old_rel = st->mapper.Meta().files[file_index].relative_path;
        if (auto upd = st->mapper.UpdateFilePath(file_index, dst_rel); !upd) {
            PushCompletion(DiskRenameFileResult{id, file_index, std::move(dst_rel), upd.error()});
            return;
        }

        const bool use_inc = st->use_incomplete_ext && file_index < st->file_finalized.size() &&
                             !st->file_finalized[file_index];
        std::filesystem::path src = st->save_path / old_rel;
        std::filesystem::path dst = st->save_path / dst_rel;
        if (use_inc) {
            src += ".!hb";
            dst += ".!hb";
        }

        std::error_code ec;
        if (std::filesystem::exists(src, ec)) {
            if (!dst.parent_path().empty()) {
                std::filesystem::create_directories(dst.parent_path(), ec);
                if (ec) {
                    (void)st->mapper.UpdateFilePath(file_index, old_rel);
                    PushCompletion(DiskRenameFileResult{id, file_index, std::move(dst_rel),
                                                        Error{ErrorCode::IoError, ec.message()}});
                    return;
                }
            }
            if (std::filesystem::exists(dst, ec)) {
                (void)st->mapper.UpdateFilePath(file_index, old_rel);
                PushCompletion(DiskRenameFileResult{
                    id, file_index, std::move(dst_rel),
                    Error{ErrorCode::IoError, "Destination file already exists"}});
                return;
            }
            std::filesystem::rename(src, dst, ec);
            if (ec) {
                (void)st->mapper.UpdateFilePath(file_index, old_rel);
                PushCompletion(DiskRenameFileResult{id, file_index, std::move(dst_rel),
                                                    Error{ErrorCode::IoError, ec.message()}});
                return;
            }
        }

        PushCompletion(DiskRenameFileResult{id, file_index, std::move(dst_rel), std::nullopt});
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

DiskStats DiskManager::GetStats() const noexcept {
    DiskStats stats;
    stats.cache_hits = cache_hits_.load(std::memory_order_relaxed);
    stats.cache_misses = cache_misses_.load(std::memory_order_relaxed);
    stats.read_ahead_blocks = read_ahead_blocks_.load(std::memory_order_relaxed);
    stats.write_syscalls = write_syscalls_.load(std::memory_order_relaxed);
    stats.coalesced_blocks_written = coalesced_blocks_written_.load(std::memory_order_relaxed);
    stats.zero_readback_verifies = zero_readback_verifies_.load(std::memory_order_relaxed);
    stats.disk_readback_verifies = disk_readback_verifies_.load(std::memory_order_relaxed);
    stats.read_syscalls = read_syscalls_.load(std::memory_order_relaxed);
    std::scoped_lock lock(registry_mutex_);
    for (const auto& [_, st] : torrents_) {
        stats.cache_bytes_used += st->cache.CurrentBytes();
    }
    return stats;
}

} // namespace harbour
