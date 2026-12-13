#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "platform/endpoint.hpp"

namespace harbour {

using NodeId = std::array<std::byte, 20>;

struct DhtContact {
    NodeId id{};
    Endpoint ep;
    std::chrono::steady_clock::time_point last_seen{std::chrono::steady_clock::now()};
    std::uint32_t fail_count{0};
    bool bep42_valid{true};

    [[nodiscard]] bool IsGood(std::chrono::steady_clock::time_point now) const noexcept {
        return fail_count == 0U && (now - last_seen) < std::chrono::minutes(15);
    }
};

[[nodiscard]] NodeId XorDistance(const NodeId& a, const NodeId& b) noexcept;
[[nodiscard]] bool DistanceLess(const NodeId& target, const NodeId& a, const NodeId& b) noexcept;

class RoutingTable {
public:
    enum class InsertOutcome { Inserted, Updated, Ignored, NeedPingEvict };

    struct InsertResult {
        InsertOutcome outcome{InsertOutcome::Ignored};
        std::optional<DhtContact> evict_candidate;
    };

    explicit RoutingTable(NodeId self_id) noexcept;

    [[nodiscard]] InsertResult InsertOrUpdate(const NodeId& id, const Endpoint& ep,
                                              std::chrono::steady_clock::time_point now);
    void MarkFailed(const NodeId& id);
    void Evict(const NodeId& id);
    [[nodiscard]] std::vector<DhtContact> FindClosest(const NodeId& target,
                                                      std::size_t k = 8) const;
    [[nodiscard]] std::vector<DhtContact> ExportGoodNodes(std::chrono::steady_clock::time_point now,
                                                          std::size_t max_nodes = 256U) const;
    [[nodiscard]] std::vector<std::size_t>
    StaleBucketIndices(std::chrono::steady_clock::time_point now) const;
    [[nodiscard]] NodeId RandomIdInBucket(std::size_t bucket_index) const noexcept;
    [[nodiscard]] std::size_t Size() const noexcept;
    [[nodiscard]] const NodeId& SelfId() const noexcept { return self_id_; }
    void ResetSelfId(NodeId new_self_id);

private:
    static constexpr std::size_t kBucketSize = 8U;
    static constexpr std::size_t kBucketCount = 160U;

    [[nodiscard]] std::size_t BucketIndex(const NodeId& id) const noexcept;

    NodeId self_id_;
    std::array<std::vector<DhtContact>, kBucketCount> buckets_;
    std::array<std::chrono::steady_clock::time_point, kBucketCount> bucket_last_changed_{};
};

} // namespace harbour
