#include "storage/block_cache.hpp"

#include <algorithm>

namespace harbour {

std::vector<CoalescedWriteSpan> CoalesceBlockRuns(std::vector<CachedBlock> blocks) {
    std::vector<CoalescedWriteSpan> spans;
    if (blocks.empty()) {
        return spans;
    }
    std::sort(blocks.begin(), blocks.end(), [](const CachedBlock& a, const CachedBlock& b) {
        if (a.piece != b.piece) {
            return a.piece < b.piece;
        }
        return a.offset < b.offset;
    });

    for (auto& blk : blocks) {
        if (blk.data.empty()) {
            continue;
        }
        if (!spans.empty() && spans.back().piece == blk.piece) {
            auto& back = spans.back();
            const std::uint64_t back_end =
                static_cast<std::uint64_t>(back.offset) + back.data.size();
            if (static_cast<std::uint64_t>(blk.offset) == back_end) {
                back.data.insert(back.data.end(), blk.data.begin(), blk.data.end());
                ++back.block_count;
                continue;
            }
            if (static_cast<std::uint64_t>(blk.offset) < back_end) {
                const std::size_t rel = static_cast<std::size_t>(blk.offset - back.offset);
                const std::size_t needed = rel + blk.data.size();
                if (needed > back.data.size()) {
                    back.data.resize(needed);
                }
                std::copy(blk.data.begin(), blk.data.end(),
                          back.data.begin() + static_cast<std::ptrdiff_t>(rel));
                ++back.block_count;
                continue;
            }
        }
        spans.push_back(CoalescedWriteSpan{
            .piece = blk.piece,
            .offset = blk.offset,
            .data = std::move(blk.data),
            .block_count = 1U,
        });
    }
    return spans;
}

BlockCache::BlockCache(std::size_t max_bytes) : max_bytes_(max_bytes) {}

std::vector<CachedBlock> BlockCache::Put(std::uint32_t piece, std::uint32_t offset,
                                         std::vector<std::byte> data, bool dirty) {
    std::vector<CachedBlock> evicted;
    const Key key = MakeKey(piece, offset);

    if (auto it = index_.find(key); it != index_.end()) {
        std::size_t cur = current_bytes_.load(std::memory_order_relaxed);
        cur -= it->second->data.size();
        it->second->data = std::move(data);
        it->second->dirty = it->second->dirty || dirty;
        cur += it->second->data.size();
        current_bytes_.store(cur, std::memory_order_relaxed);
        lru_.splice(lru_.begin(), lru_, it->second);
    } else {
        current_bytes_.fetch_add(data.size(), std::memory_order_relaxed);
        lru_.push_front(
            CachedBlock{.piece = piece, .offset = offset, .data = std::move(data), .dirty = dirty});
        index_.emplace(key, lru_.begin());
    }

    while (current_bytes_.load(std::memory_order_relaxed) > max_bytes_ && lru_.size() > 1U) {
        auto tail = std::prev(lru_.end());
        const Key tail_key = MakeKey(tail->piece, tail->offset);
        current_bytes_.fetch_sub(tail->data.size(), std::memory_order_relaxed);
        if (tail->dirty) {
            evicted.push_back(std::move(*tail));
        }
        index_.erase(tail_key);
        lru_.pop_back();
    }
    return evicted;
}

std::optional<std::vector<std::byte>> BlockCache::Get(std::uint32_t piece, std::uint32_t offset) {
    const Key key = MakeKey(piece, offset);
    auto it = index_.find(key);
    if (it == index_.end()) {
        return std::nullopt;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->data;
}

std::vector<CachedBlock> BlockCache::CollectPieceBlocks(std::uint32_t piece) const {
    std::vector<CachedBlock> blocks;
    for (const auto& blk : lru_) {
        if (blk.piece == piece) {
            blocks.push_back(blk);
        }
    }
    std::sort(blocks.begin(), blocks.end(),
              [](const CachedBlock& a, const CachedBlock& b) { return a.offset < b.offset; });
    return blocks;
}

std::vector<CachedBlock> BlockCache::TakePieceDirty(std::uint32_t piece) {
    std::vector<CachedBlock> dirty_blocks;
    for (auto it = lru_.begin(); it != lru_.end(); ++it) {
        if (it->piece == piece && it->dirty) {
            it->dirty = false;
            dirty_blocks.push_back(*it);
        }
    }
    return dirty_blocks;
}

std::vector<CachedBlock> BlockCache::DrainDirty() {
    std::vector<CachedBlock> dirty_blocks;
    for (auto& blk : lru_) {
        if (blk.dirty) {
            blk.dirty = false;
            dirty_blocks.push_back(blk);
        }
    }
    return dirty_blocks;
}

void BlockCache::ClearPiece(std::uint32_t piece) {
    for (auto it = lru_.begin(); it != lru_.end();) {
        if (it->piece == piece) {
            current_bytes_.fetch_sub(it->data.size(), std::memory_order_relaxed);
            index_.erase(MakeKey(it->piece, it->offset));
            it = lru_.erase(it);
        } else {
            ++it;
        }
    }
}

void BlockCache::ClearAll() noexcept {
    lru_.clear();
    index_.clear();
    current_bytes_.store(0U, std::memory_order_relaxed);
}

} // namespace harbour
