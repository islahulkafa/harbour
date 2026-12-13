#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>

#include "dht/routing_table.hpp"
#include "platform/endpoint.hpp"

namespace harbour {

[[nodiscard]] bool IsLocalOrPrivateIp(const IpAddress& ip) noexcept;

[[nodiscard]] std::uint32_t ComputeBep42Crc(const IpAddress& ip, std::uint8_t r) noexcept;

[[nodiscard]] NodeId GenerateBep42NodeId(const IpAddress& ip,
                                         std::optional<std::uint8_t> fixed_rand = std::nullopt);

[[nodiscard]] bool VerifyBep42NodeId(const NodeId& id, const IpAddress& ip) noexcept;

[[nodiscard]] std::uint64_t SubnetKey(const IpAddress& ip) noexcept;

class ExternalIpVoter {
public:
    explicit ExternalIpVoter(std::size_t quorum = 3U) noexcept : quorum_(quorum) {}

    [[nodiscard]] std::optional<IpAddress>
    RecordVote(const IpAddress& reporter_ip, const IpAddress& observed_ip);

    [[nodiscard]] const std::optional<IpAddress>& ConsensusIp() const noexcept {
        return consensus_ip_;
    }
    void Clear() noexcept;

private:
    std::size_t quorum_{3U};
    std::map<IpAddress, std::set<IpAddress>> votes_;
    std::optional<IpAddress> consensus_ip_;
};

class DhtBloomFilter {
public:
    static constexpr std::size_t kByteSize = 256U;
    static constexpr std::size_t kBitSize = kByteSize * 8U;

    DhtBloomFilter() noexcept = default;
    explicit DhtBloomFilter(std::array<std::byte, kByteSize> bytes) noexcept : bits_(bytes) {}

    void Insert(const IpAddress& ip) noexcept;
    void Merge(const DhtBloomFilter& other) noexcept;
    [[nodiscard]] std::uint32_t EstimateCount() const noexcept;

    [[nodiscard]] const std::array<std::byte, kByteSize>& Bytes() const noexcept { return bits_; }
    [[nodiscard]] static std::optional<DhtBloomFilter>
    FromBytes(std::span<const std::byte> data) noexcept;

private:
    void SetBit(std::size_t bit_idx) noexcept;

    std::array<std::byte, kByteSize> bits_{};
};

} // namespace harbour
