#include "dht/routing_table.hpp"

#include <algorithm>
#include <bit>

namespace harbour {

NodeId XorDistance(const NodeId& a, const NodeId& b) noexcept {
    NodeId out{};
    for (std::size_t i = 0; i < 20U; ++i) {
        out[i] = a[i] ^ b[i];
    }
    return out;
}

bool DistanceLess(const NodeId& target, const NodeId& a, const NodeId& b) noexcept {
    const auto da = XorDistance(target, a);
    const auto db = XorDistance(target, b);
    for (std::size_t i = 0; i < 20U; ++i) {
        if (da[i] != db[i]) {
            return std::to_integer<std::uint8_t>(da[i]) < std::to_integer<std::uint8_t>(db[i]);
        }
    }
    return false;
}

RoutingTable::RoutingTable(NodeId self_id) noexcept : self_id_(self_id) {}

std::size_t RoutingTable::BucketIndex(const NodeId& id) const noexcept {
    const auto dist = XorDistance(self_id_, id);
    for (std::size_t byte_idx = 0; byte_idx < 20U; ++byte_idx) {
        const auto val = std::to_integer<std::uint8_t>(dist[byte_idx]);
        if (val != 0U) {
            return byte_idx * 8U + static_cast<std::size_t>(std::countl_zero(val));
        }
    }
    return kBucketCount - 1U;
}

RoutingTable::InsertResult RoutingTable::InsertOrUpdate(
    const NodeId& id,
    const Endpoint& ep,
    std::chrono::steady_clock::time_point now
) {
    if (id == self_id_ || ep.port == 0U) {
        return {InsertOutcome::Ignored, std::nullopt};
    }
    const std::size_t bidx = BucketIndex(id);
    auto& bucket = buckets_[bidx];

    for (auto it = bucket.begin(); it != bucket.end(); ++it) {
        if (it->id == id) {
            DhtContact updated = *it;
            updated.ep = ep;
            updated.last_seen = now;
            updated.fail_count = 0;
            bucket.erase(it);
            bucket.push_back(updated);
            return {InsertOutcome::Updated, std::nullopt};
        }
    }

    if (bucket.size() < kBucketSize) {
        bucket.push_back(DhtContact{id, ep, now, 0U});
        return {InsertOutcome::Inserted, std::nullopt};
    }

    for (const auto& c : bucket) {
        if (c.fail_count >= 2U) {
            const NodeId bad_id = c.id;
            std::erase_if(bucket, [&](const DhtContact& x) { return x.id == bad_id; });
            bucket.push_back(DhtContact{id, ep, now, 0U});
            return {InsertOutcome::Inserted, std::nullopt};
        }
    }

    for (const auto& c : bucket) {
        if (!c.IsGood(now)) {
            return {InsertOutcome::NeedPingEvict, c};
        }
    }

    return {InsertOutcome::Ignored, std::nullopt};
}

void RoutingTable::MarkFailed(const NodeId& id) {
    if (id == self_id_) return;
    auto& bucket = buckets_[BucketIndex(id)];
    for (auto& c : bucket) {
        if (c.id == id) {
            ++c.fail_count;
            break;
        }
    }
}

void RoutingTable::Evict(const NodeId& id) {
    if (id == self_id_) return;
    auto& bucket = buckets_[BucketIndex(id)];
    std::erase_if(bucket, [&](const DhtContact& c) { return c.id == id; });
}

std::vector<DhtContact> RoutingTable::FindClosest(const NodeId& target, std::size_t k) const {
    std::vector<DhtContact> all;
    for (const auto& b : buckets_) {
        all.insert(all.end(), b.begin(), b.end());
    }
    const std::size_t take = std::min(k, all.size());
    std::partial_sort(
        all.begin(),
        all.begin() + static_cast<std::ptrdiff_t>(take),
        all.end(),
        [&](const DhtContact& a, const DhtContact& b) { return DistanceLess(target, a.id, b.id); }
    );
    all.resize(take);
    return all;
}

std::size_t RoutingTable::Size() const noexcept {
    std::size_t total = 0;
    for (const auto& b : buckets_) {
        total += b.size();
    }
    return total;
}

} // namespace harbour
