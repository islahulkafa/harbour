#include "dht/routing_table.hpp"

#include <algorithm>
#include <bit>

#include "crypto/random.hpp"
#include "dht/dht_security.hpp"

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

RoutingTable::RoutingTable(NodeId self_id) noexcept : self_id_(self_id) {
    bucket_last_changed_.fill(std::chrono::steady_clock::now());
}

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

RoutingTable::InsertResult RoutingTable::InsertOrUpdate(const NodeId& id, const Endpoint& ep,
                                                        std::chrono::steady_clock::time_point now) {
    if (id == self_id_ || ep.port == 0U) {
        return {InsertOutcome::Ignored, std::nullopt};
    }
    const std::size_t bidx = BucketIndex(id);
    auto& bucket = buckets_[bidx];
    const bool valid_bep42 = VerifyBep42NodeId(id, ep.ip);
    const bool is_public = !IsLocalOrPrivateIp(ep.ip);

    for (auto it = bucket.begin(); it != bucket.end(); ++it) {
        if (it->id == id) {
            DhtContact updated = *it;
            updated.ep = ep;
            updated.last_seen = now;
            updated.fail_count = 0;
            updated.bep42_valid = valid_bep42;
            bucket.erase(it);
            bucket.push_back(updated);
            bucket_last_changed_[bidx] = now;
            return {InsertOutcome::Updated, std::nullopt};
        }
    }

    if (is_public) {
        const std::uint64_t subnet = SubnetKey(ep.ip);
        for (const auto& b : buckets_) {
            for (const auto& existing : b) {
                if (existing.ep.ip == ep.ip && existing.id != id) {
                    return {InsertOutcome::Ignored, std::nullopt};
                }
            }
        }
        for (const auto& existing : bucket) {
            if (!IsLocalOrPrivateIp(existing.ep.ip) && SubnetKey(existing.ep.ip) == subnet) {
                return {InsertOutcome::Ignored, std::nullopt};
            }
        }
    }

    if (bucket.size() < kBucketSize) {
        bucket.push_back(DhtContact{id, ep, now, 0U, valid_bep42});
        bucket_last_changed_[bidx] = now;
        return {InsertOutcome::Inserted, std::nullopt};
    }

    for (const auto& c : bucket) {
        if (c.fail_count >= 2U) {
            const NodeId bad_id = c.id;
            std::erase_if(bucket, [&](const DhtContact& x) { return x.id == bad_id; });
            bucket.push_back(DhtContact{id, ep, now, 0U, valid_bep42});
            bucket_last_changed_[bidx] = now;
            return {InsertOutcome::Inserted, std::nullopt};
        }
    }

    if (valid_bep42) {
        for (const auto& c : bucket) {
            if (!c.bep42_valid) {
                const NodeId weak_id = c.id;
                std::erase_if(bucket, [&](const DhtContact& x) { return x.id == weak_id; });
                bucket.push_back(DhtContact{id, ep, now, 0U, valid_bep42});
                bucket_last_changed_[bidx] = now;
                return {InsertOutcome::Inserted, std::nullopt};
            }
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
    if (id == self_id_)
        return;
    auto& bucket = buckets_[BucketIndex(id)];
    for (auto& c : bucket) {
        if (c.id == id) {
            ++c.fail_count;
            break;
        }
    }
}

void RoutingTable::Evict(const NodeId& id) {
    if (id == self_id_)
        return;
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
        all.begin(), all.begin() + static_cast<std::ptrdiff_t>(take), all.end(),
        [&](const DhtContact& a, const DhtContact& b) { return DistanceLess(target, a.id, b.id); });
    all.resize(take);
    return all;
}

std::vector<DhtContact> RoutingTable::ExportGoodNodes(std::chrono::steady_clock::time_point now,
                                                      std::size_t max_nodes) const {
    std::vector<DhtContact> out;
    for (const auto& b : buckets_) {
        for (const auto& c : b) {
            if (c.fail_count == 0U && (now - c.last_seen) < std::chrono::minutes(30)) {
                out.push_back(c);
            }
        }
    }
    if (out.size() > max_nodes) {
        std::ranges::sort(out, [](const DhtContact& a, const DhtContact& b) {
            return a.last_seen > b.last_seen;
        });
        out.resize(max_nodes);
    }
    return out;
}

std::vector<std::size_t>
RoutingTable::StaleBucketIndices(std::chrono::steady_clock::time_point now) const {
    std::vector<std::size_t> stale;
    for (std::size_t i = 0; i < kBucketCount; ++i) {
        if (!buckets_[i].empty() && (now - bucket_last_changed_[i]) >= std::chrono::minutes(15)) {
            stale.push_back(i);
        }
    }
    return stale;
}

NodeId RoutingTable::RandomIdInBucket(std::size_t bucket_index) const noexcept {
    NodeId target{};
    (void)FillRandomBytes(target);
    const std::size_t clamped = std::min(bucket_index, kBucketCount - 1U);
    const std::size_t byte_idx = clamped / 8U;
    const std::size_t bit_in_byte = 7U - (clamped % 8U);

    for (std::size_t i = 0; i < byte_idx; ++i) {
        target[i] = self_id_[i];
    }
    const auto self_b = std::to_integer<std::uint8_t>(self_id_[byte_idx]);
    auto tgt_b = std::to_integer<std::uint8_t>(target[byte_idx]);
    const auto high_mask = static_cast<std::uint8_t>(0xFFU << (bit_in_byte + 1U));
    const auto diff_bit = static_cast<std::uint8_t>(1U << bit_in_byte);
    tgt_b = static_cast<std::uint8_t>((tgt_b & ~high_mask) | (self_b & high_mask));
    tgt_b = static_cast<std::uint8_t>((tgt_b & ~diff_bit) | ((self_b ^ diff_bit) & diff_bit));
    target[byte_idx] = static_cast<std::byte>(tgt_b);
    return target;
}

std::size_t RoutingTable::Size() const noexcept {
    std::size_t total = 0;
    for (const auto& b : buckets_) {
        total += b.size();
    }
    return total;
}

void RoutingTable::ResetSelfId(NodeId new_self_id) {
    if (new_self_id == self_id_) {
        return;
    }
    std::vector<DhtContact> existing;
    for (auto& b : buckets_) {
        for (auto& c : b) {
            if (c.fail_count < 2U) {
                existing.push_back(c);
            }
        }
        b.clear();
    }
    self_id_ = new_self_id;
    const auto now = std::chrono::steady_clock::now();
    bucket_last_changed_.fill(now);
    for (const auto& c : existing) {
        (void)InsertOrUpdate(c.id, c.ep, c.last_seen);
    }
}

} // namespace harbour
