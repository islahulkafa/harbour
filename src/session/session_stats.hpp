#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

struct LifetimeStats {
    std::uint64_t all_time_downloaded_bytes{0};
    std::uint64_t all_time_uploaded_bytes{0};
    std::uint64_t all_time_wasted_bytes{0};
    std::uint64_t all_time_hashfail_bytes{0};
    std::uint64_t all_time_hashfail_count{0};
    std::uint64_t session_count{0};

    [[nodiscard]] bool operator==(const LifetimeStats&) const = default;
};

struct GlobalStatsSnapshot {
    std::uint64_t all_time_downloaded_bytes{0};
    std::uint64_t all_time_uploaded_bytes{0};
    std::uint64_t all_time_wasted_bytes{0};
    std::uint64_t all_time_hashfail_bytes{0};
    std::uint64_t all_time_hashfail_count{0};
    std::uint64_t session_downloaded_bytes{0};
    std::uint64_t session_uploaded_bytes{0};
    std::uint64_t session_wasted_bytes{0};
    std::uint64_t session_hashfail_bytes{0};
    std::uint64_t session_hashfail_count{0};
    std::uint64_t session_count{0};
    std::uint32_t tcp_peers{0};
    std::uint32_t utp_peers{0};
    std::uint32_t socks5_peers{0};
    std::uint32_t ipv4_peers{0};
    std::uint32_t ipv6_peers{0};

    [[nodiscard]] bool operator==(const GlobalStatsSnapshot&) const = default;
};

[[nodiscard]] std::vector<std::byte> EncodeLifetimeStats(const LifetimeStats& stats);
[[nodiscard]] Result<LifetimeStats> DecodeLifetimeStats(std::span<const std::byte> data);

} // namespace harbour
