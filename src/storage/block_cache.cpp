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

    std::size_t i = 0U;
    while (i < blocks.size()) {
        if (!blocks[i].data || blocks[i].data->empty()) {
            ++i;
            continue;
        }
        const std::uint32_t piece = blocks[i].piece;
        const std::uint32_t start_offset = blocks[i].offset;
        std::uint64_t run_end =
            static_cast<std::uint64_t>(start_offset) + blocks[i].data->size();
        std::size_t j = i + 1U;
        while (j < blocks.size() && blocks[j].piece == piece) {
            if (!blocks[j].data || blocks[j].data->empty()) {
                ++j;
                continue;
            }
            const std::uint64_t blk_start = blocks[j].offset;
            if (blk_start > run_end) {
                break;
            }
            const std::uint64_t blk_end = blk_start + blocks[j].data->size();
            if (blk_end > run_end) {
                run_end = blk_end;
            }
            ++j;
        }

        const std::size_t total_len = static_cast<std::size_t>(run_end - start_offset);
        std::vector<std::byte> merged;
        merged.reserve(total_len);
        std::size_t count = 0U;
        for (std::size_t k = i; k < j; ++k) {
            if (!blocks[k].data || blocks[k].data->empty()) {
                continue;
            }
            const std::size_t rel = static_cast<std::size_t>(blocks[k].offset - start_offset);
            const auto& data = *blocks[k].data;
            // A run has no gaps; only overlapping bytes need to be overwritten.
            const auto overlap = std::min(data.size(), merged.size() - rel);
            std::copy_n(data.begin(), overlap,
                        merged.begin() + static_cast<std::ptrdiff_t>(rel));
            merged.insert(merged.end(), data.begin() + static_cast<std::ptrdiff_t>(overlap),
                          data.end());
            ++count;
        }

        spans.push_back(CoalescedWriteSpan{
            .piece = piece,
            .offset = start_offset,
            .data = std::move(merged),
            .block_count = count,
        });
        i = j;
    }
    return spans;
}

BlockCache::BlockCache(std::size_t max_bytes) : max_bytes_(max_bytes) {}

void BlockCache::RemoveFromPieceIndex(std::uint32_t piece, Key key) {
    auto pit = piece_index_.find(piece);
    if (pit == piece_index_.end()) {
        return;
    }
    auto& vec = pit->second;
    for (std::size_t i = 0U; i < vec.size(); ++i) {
        if (MakeKey(vec[i]->piece, vec[i]->offset) == key) {
            vec[i] = vec.back();
            vec.pop_back();
            break;
        }
    }
    if (vec.empty()) {
        piece_index_.erase(pit);
    }
}

std::vector<CachedBlock> BlockCache::Put(std::uint32_t piece, std::uint32_t offset,
                                         std::vector<std::byte> data, bool dirty) {
    return Put(piece, offset, std::make_shared<const std::vector<std::byte>>(std::move(data)),
               dirty);
}

std::vector<CachedBlock> BlockCache::Put(std::uint32_t piece, std::uint32_t offset,
                                         BlockBuffer data, bool dirty) {
    std::vector<CachedBlock> evicted;
    if (!data) {
        data = std::make_shared<const std::vector<std::byte>>();
    }
    const Key key = MakeKey(piece, offset);
    const std::size_t new_size = data->size();

    if (auto it = index_.find(key); it != index_.end()) {
        std::size_t cur = current_bytes_.load(std::memory_order_relaxed);
        cur -= it->second->data ? it->second->data->size() : 0U;
        it->second->data = std::move(data);
        it->second->dirty = it->second->dirty || dirty;
        cur += new_size;
        current_bytes_.store(cur, std::memory_order_relaxed);
        lru_.splice(lru_.begin(), lru_, it->second);
    } else {
        current_bytes_.fetch_add(new_size, std::memory_order_relaxed);
        lru_.push_front(
            CachedBlock{.piece = piece, .offset = offset, .data = std::move(data), .dirty = dirty});
        index_.emplace(key, lru_.begin());
        piece_index_[piece].push_back(lru_.begin());
    }

    while (current_bytes_.load(std::memory_order_relaxed) > max_bytes_ && lru_.size() > 1U) {
        auto tail = std::prev(lru_.end());
        const Key tail_key = MakeKey(tail->piece, tail->offset);
        const std::size_t tail_size = tail->data ? tail->data->size() : 0U;
        current_bytes_.fetch_sub(tail_size, std::memory_order_relaxed);
        if (tail->dirty) {
            evicted.push_back(std::move(*tail));
        }
        RemoveFromPieceIndex(tail->piece, tail_key);
        index_.erase(tail_key);
        lru_.pop_back();
    }
    return evicted;
}

std::optional<BlockBuffer> BlockCache::Get(std::uint32_t piece, std::uint32_t offset) {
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
    const auto pit = piece_index_.find(piece);
    if (pit == piece_index_.end()) {
        return blocks;
    }
    blocks.reserve(pit->second.size());
    for (const auto& it : pit->second) {
        blocks.push_back(*it);
    }
    std::sort(blocks.begin(), blocks.end(),
              [](const CachedBlock& a, const CachedBlock& b) { return a.offset < b.offset; });
    return blocks;
}

std::vector<CachedBlock> BlockCache::TakePieceDirty(std::uint32_t piece) {
    std::vector<CachedBlock> dirty_blocks;
    const auto pit = piece_index_.find(piece);
    if (pit == piece_index_.end()) {
        return dirty_blocks;
    }
    for (const auto& it : pit->second) {
        if (it->dirty) {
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
    const auto pit = piece_index_.find(piece);
    if (pit == piece_index_.end()) {
        return;
    }
    for (const auto& it : pit->second) {
        const std::size_t sz = it->data ? it->data->size() : 0U;
        current_bytes_.fetch_sub(sz, std::memory_order_relaxed);
        index_.erase(MakeKey(it->piece, it->offset));
        lru_.erase(it);
    }
    piece_index_.erase(pit);
}

void BlockCache::ClearAll() noexcept {
    lru_.clear();
    index_.clear();
    piece_index_.clear();
    current_bytes_.store(0U, std::memory_order_relaxed);
}

} // namespace harbour
