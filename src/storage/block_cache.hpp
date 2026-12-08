#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
#include <unordered_map>
#include <vector>

namespace harbour {

struct CachedBlock {
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    std::vector<std::byte> data;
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
                                               std::vector<std::byte> data, bool dirty);

    [[nodiscard]] std::optional<std::vector<std::byte>> Get(std::uint32_t piece,
                                                            std::uint32_t offset);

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
    [[nodiscard]] static constexpr Key MakeKey(std::uint32_t piece, std::uint32_t offset) noexcept {
        return (static_cast<std::uint64_t>(piece) << 32ULL) | offset;
    }

    std::size_t max_bytes_;
    std::atomic<std::size_t> current_bytes_{0};
    std::list<CachedBlock> lru_;
    std::unordered_map<Key, std::list<CachedBlock>::iterator> index_;
};

} // namespace harbour
