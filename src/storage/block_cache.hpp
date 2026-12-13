#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace harbour {

using BlockBuffer = std::shared_ptr<const std::vector<std::byte>>;

struct CachedBlock {
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    BlockBuffer data;
    bool dirty{false};
};

struct CoalescedWriteSpan {
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    std::vector<std::byte> data;
    std::size_t block_count{0};
};

[[nodiscard]] std::vector<CoalescedWriteSpan> CoalesceBlockRuns(std::vector<CachedBlock> blocks);

class BlockCache {
public:
    explicit BlockCache(std::size_t max_bytes = 32ULL * 1024ULL * 1024ULL);

    [[nodiscard]] std::vector<CachedBlock> Put(std::uint32_t piece, std::uint32_t offset,
                                               BlockBuffer data, bool dirty);
    [[nodiscard]] std::vector<CachedBlock> Put(std::uint32_t piece, std::uint32_t offset,
                                               std::vector<std::byte> data, bool dirty);

    [[nodiscard]] std::optional<BlockBuffer> Get(std::uint32_t piece, std::uint32_t offset);

    [[nodiscard]] std::vector<CachedBlock> CollectPieceBlocks(std::uint32_t piece) const;
    [[nodiscard]] std::vector<CachedBlock> TakePieceDirty(std::uint32_t piece);
    [[nodiscard]] std::vector<CachedBlock> DrainDirty();
    void ClearPiece(std::uint32_t piece);
    void ClearAll() noexcept;

    [[nodiscard]] std::size_t CurrentBytes() const noexcept {
        return current_bytes_.load(std::memory_order_relaxed);
    }

private:
    using Key = std::uint64_t;
    using ListIter = std::list<CachedBlock>::iterator;

    [[nodiscard]] static constexpr Key MakeKey(std::uint32_t piece, std::uint32_t offset) noexcept {
        return (static_cast<std::uint64_t>(piece) << 32ULL) | offset;
    }

    void RemoveFromPieceIndex(std::uint32_t piece, Key key);

    std::size_t max_bytes_;
    std::atomic<std::size_t> current_bytes_{0};
    std::list<CachedBlock> lru_;
    std::unordered_map<Key, ListIter> index_;
    std::unordered_map<std::uint32_t, std::vector<ListIter>> piece_index_;
};

} // namespace harbour
