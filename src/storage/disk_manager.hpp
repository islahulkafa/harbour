#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <variant>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha256.hpp"
#include "platform/file.hpp"
#include "platform/thread_pool.hpp"
#include "storage/block_cache.hpp"
#include "storage/piece_mapper.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

using TorrentId = std::uint32_t;

struct DiskWriteResult {
    TorrentId torrent_id{0};
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    std::optional<Error> error;
};

struct DiskReadResult {
    TorrentId torrent_id{0};
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    std::uint64_t request_tag{0};
    Result<std::vector<std::byte>> data;
};

struct DiskVerifyResult {
    TorrentId torrent_id{0};
    std::uint32_t piece{0};
    bool passed{false};
    std::optional<Error> error;
    std::vector<Sha256Hash> block_hashes;
};

struct DiskBlockHashesResult {
    TorrentId torrent_id{0};
    std::uint32_t piece{0};
    std::uint64_t request_tag{0};
    Result<std::vector<Sha256Hash>> block_hashes;
};

struct DiskCheckResult {
    TorrentId torrent_id{0};
    Result<std::vector<bool>> have_pieces;
};

struct DiskFlushResult {
    TorrentId torrent_id{0};
    std::optional<Error> error;
};

struct DiskMoveResult {
    TorrentId torrent_id{0};
    std::filesystem::path new_save_path;
    std::optional<Error> error;
};

struct DiskFinalizeResult {
    TorrentId torrent_id{0};
    std::optional<Error> error;
};

struct DiskRenameFileResult {
    TorrentId torrent_id{0};
    std::size_t file_index{0};
    std::filesystem::path new_relative_path;
    std::optional<Error> error;
};

struct DiskStats {
    std::uint64_t cache_hits{0};
    std::uint64_t cache_misses{0};
    std::uint64_t read_ahead_blocks{0};
    std::uint64_t write_syscalls{0};
    std::uint64_t coalesced_blocks_written{0};
    std::uint64_t zero_readback_verifies{0};
    std::uint64_t disk_readback_verifies{0};
    std::uint64_t read_syscalls{0};
    std::size_t cache_bytes_used{0};
};

using DiskCompletion =
    std::variant<DiskWriteResult, DiskReadResult, DiskVerifyResult, DiskCheckResult,
                 DiskFlushResult, DiskMoveResult, DiskFinalizeResult, DiskRenameFileResult,
                 DiskBlockHashesResult>;

class DiskManager {
public:
    using WakeCallback = std::function<void()>;

    DiskManager(std::size_t io_threads, std::size_t cache_bytes_per_torrent,
                WakeCallback wake_callback);
    ~DiskManager() noexcept;

    DiskManager(const DiskManager&) = delete;
    DiskManager& operator=(const DiskManager&) = delete;
    DiskManager(DiskManager&&) = delete;
    DiskManager& operator=(DiskManager&&) = delete;

    [[nodiscard]] Result<void> RegisterTorrent(TorrentId id, TorrentMeta meta,
                                               std::filesystem::path save_path,
                                               std::vector<FilePriority> priorities,
                                               bool use_incomplete_ext = false,
                                               bool preallocate_files = false);
    void UpdatePriorities(TorrentId id, std::vector<FilePriority> priorities);
    void AsyncUpdatePieceLayers(TorrentId id, std::map<Sha256Hash, std::vector<Sha256Hash>> layers);
    void UnregisterTorrent(TorrentId id);
    void ClearPieceCache(TorrentId id, std::uint32_t piece);

    void AsyncWriteBlock(TorrentId id, std::uint32_t piece, std::uint32_t offset,
                         std::vector<std::byte> data);
    void AsyncReadBlock(TorrentId id, std::uint32_t piece, std::uint32_t offset,
                        std::uint32_t length, std::uint64_t request_tag = 0);
    void AsyncVerifyPiece(TorrentId id, std::uint32_t piece);
    void AsyncComputePieceBlockHashes(TorrentId id, std::uint32_t piece,
                                      std::uint64_t request_tag = 0);
    void AsyncCheckExistingData(TorrentId id);
    void AsyncFlushTorrent(TorrentId id);
    void AsyncFinalizeFile(TorrentId id, std::size_t file_index);
    void AsyncFinalizeTorrent(TorrentId id);
    void AsyncMoveTorrent(TorrentId id, std::filesystem::path new_save_path);
    void AsyncRenameFile(TorrentId id, std::size_t file_index,
                         std::filesystem::path new_relative_path);

    [[nodiscard]] std::vector<DiskCompletion> PopCompletions();
    [[nodiscard]] DiskStats GetStats() const noexcept;

private:
    struct TorrentStorage {
        PieceMapper mapper;
        std::filesystem::path save_path;
        std::vector<FilePriority> priorities;
        bool use_incomplete_ext{false};
        bool preallocate_files{false};
        std::vector<bool> file_finalized;
        BlockCache cache;
        std::vector<std::optional<NativeFile>> files;
        std::optional<NativeFile> parts_file;

        TorrentStorage(TorrentMeta meta, std::filesystem::path path,
                       std::vector<FilePriority> prios, std::size_t cache_limit,
                       bool incomplete_ext, bool preallocate)
            : mapper(std::move(meta)), save_path(std::move(path)), priorities(std::move(prios)),
              use_incomplete_ext(incomplete_ext), preallocate_files(preallocate),
              file_finalized(mapper.Meta().files.size(), !incomplete_ext), cache(cache_limit),
              files(mapper.Meta().files.size()) {}
    };

    [[nodiscard]] std::filesystem::path
    ResolvePhysicalPath(TorrentStorage& st, std::size_t file_index, bool for_write) const;
    [[nodiscard]] Result<void> FinalizeFileLocked(TorrentStorage& st, std::size_t file_index);

    [[nodiscard]] Result<void> WriteRangeToStorage(TorrentStorage& st, std::uint32_t piece,
                                                   std::uint32_t offset,
                                                   std::span<const std::byte> data);
    [[nodiscard]] Result<void> FlushBlocksCoalesced(TorrentStorage& st,
                                                    std::vector<CachedBlock> blocks);
    [[nodiscard]] Result<std::vector<std::byte>>
    ReadRangeFromStorage(TorrentStorage& st, std::uint32_t piece, std::uint32_t offset,
                         std::uint32_t length, bool read_only_existing);
    [[nodiscard]] Result<std::vector<std::byte>>
    AssemblePiece(TorrentStorage& st, std::uint32_t piece, bool read_only_existing);

    void PushCompletion(DiskCompletion completion);

    std::size_t cache_bytes_per_torrent_;
    WakeCallback wake_callback_;
    mutable std::mutex registry_mutex_;
    std::unordered_map<TorrentId, std::shared_ptr<TorrentStorage>> torrents_;
    std::mutex completion_mutex_;
    std::vector<DiskCompletion> completions_;
    std::atomic<std::uint64_t> cache_hits_{0};
    std::atomic<std::uint64_t> cache_misses_{0};
    std::atomic<std::uint64_t> read_ahead_blocks_{0};
    std::atomic<std::uint64_t> write_syscalls_{0};
    std::atomic<std::uint64_t> coalesced_blocks_written_{0};
    std::atomic<std::uint64_t> zero_readback_verifies_{0};
    std::atomic<std::uint64_t> disk_readback_verifies_{0};
    std::atomic<std::uint64_t> read_syscalls_{0};
    // Single serialized I/O thread guarantees write->verify->flush ordering while staying off
    // reactor; hash_pool_ parallelizes CPU-bound SHA-1 / BEP 52 Merkle verification.
    ThreadPool pool_;
    ThreadPool hash_pool_;
};

} // namespace harbour
