#include "storage/block_cache.hpp"

namespace harbour {

BlockCache::BlockCache(std::size_t max_bytes) : max_bytes_(max_bytes) {}

std::vector<CachedBlock> BlockCache::Put(
    std::uint32_t piece,
    std::uint32_t offset,
    std::vector<std::byte> data,
    bool dirty
) {
    std::vector<CachedBlock> evicted;
    const Key key = MakeKey(piece, offset);

    if (auto it = index_.find(key); it != index_.end()) {
        current_bytes_ -= it->second->data.size();
        it->second->data = std::move(data);
        it->second->dirty = it->second->dirty || dirty;
        current_bytes_ += it->second->data.size();
        lru_.splice(lru_.begin(), lru_, it->second);
    } else {
        current_bytes_ += data.size();
        lru_.push_front(CachedBlock{
            .piece = piece,
            .offset = offset,
            .data = std::move(data),
            .dirty = dirty
        });
        index_.emplace(key, lru_.begin());
    }

    while (current_bytes_ > max_bytes_ && lru_.size() > 1U) {
        auto tail = std::prev(lru_.end());
        const Key tail_key = MakeKey(tail->piece, tail->offset);
        current_bytes_ -= tail->data.size();
        if (tail->dirty) {
            evicted.push_back(std::move(*tail));
        }
        index_.erase(tail_key);
        lru_.pop_back();
    }
    return evicted;
}

std::optional<std::vector<std::byte>> BlockCache::Get(
    std::uint32_t piece,
    std::uint32_t offset
) {
    const Key key = MakeKey(piece, offset);
    auto it = index_.find(key);
    if (it == index_.end()) {
        return std::nullopt;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->data;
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
            current_bytes_ -= it->data.size();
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
    current_bytes_ = 0;
}

} // namespace harbour
