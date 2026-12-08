#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

inline constexpr std::size_t kUtpHeaderSize = 20U;
inline constexpr std::size_t kUtpMaxPayload = 1380U;

enum class UtpPacketType : std::uint8_t {
    Data = 0,
    Fin = 1,
    State = 2,
    Reset = 3,
    Syn = 4
};

struct UtpHeader {
    UtpPacketType type{UtpPacketType::Data};
    std::uint8_t version{1};
    std::uint8_t extension{0};
    std::uint16_t connection_id{0};
    std::uint32_t timestamp_us{0};
    std::uint32_t timestamp_diff_us{0};
    std::uint32_t wnd_size{0};
    std::uint16_t seq_nr{0};
    std::uint16_t ack_nr{0};
};

struct UtpDecodedPacket {
    UtpHeader header;
    std::vector<std::uint8_t> sack_bitmask;
    std::span<const std::byte> payload;
};

[[nodiscard]] bool IsLikelyUtpPacket(std::span<const std::byte> data) noexcept;

[[nodiscard]] std::vector<std::byte> EncodeUtpPacket(
    const UtpHeader& header,
    std::span<const std::uint8_t> sack_bitmask = {},
    std::span<const std::byte> payload = {}
);

[[nodiscard]] Result<UtpDecodedPacket> DecodeUtpPacket(std::span<const std::byte> data);

class LedbatController {
public:
    static constexpr std::uint32_t kTargetDelayUs = 100'000U;
    static constexpr std::uint32_t kMinCwndBytes = 2U * kUtpMaxPayload;
    static constexpr std::uint32_t kMaxCwndBytes = 2U * 1024U * 1024U;
    static constexpr std::size_t kBaseDelayBuckets = 4U;
    static constexpr std::uint64_t kBucketDurationUs = 30'000'000ULL;

    LedbatController() noexcept;

    void OnDelaySample(std::uint32_t delay_us, std::uint64_t now_us) noexcept;
    void OnBytesAcked(std::uint32_t acked_bytes, std::uint32_t latest_delay_us, std::uint64_t now_us) noexcept;
    void OnPacketLoss() noexcept;

    [[nodiscard]] std::uint32_t CwndBytes() const noexcept { return cwnd_bytes_; }
    [[nodiscard]] std::uint32_t BaseDelayUs() const noexcept { return cached_base_delay_us_; }

private:
    void AdvanceBuckets(std::uint64_t now_us) noexcept;

    std::uint32_t cwnd_bytes_{4U * kUtpMaxPayload};
    std::array<std::uint32_t, kBaseDelayBuckets> base_buckets_{};
    std::uint64_t bucket_start_us_{0};
    std::uint32_t cached_base_delay_us_{0};
    bool has_sample_{false};
};

} // namespace harbour
