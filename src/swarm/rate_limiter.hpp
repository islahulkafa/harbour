#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace harbour {

class RateLimiter {
public:
    explicit RateLimiter(std::uint64_t bytes_per_sec = 0) noexcept;

    void SetLimitBytesPerSec(std::uint64_t bytes_per_sec) noexcept;
    [[nodiscard]] std::uint64_t LimitBytesPerSec() const noexcept { return limit_bps_; }

    void Reset(std::chrono::steady_clock::time_point now) noexcept;
    void Refill(std::chrono::steady_clock::time_point now) noexcept;
    [[nodiscard]] std::size_t TryConsume(std::size_t requested) noexcept;

private:
    std::uint64_t limit_bps_{0};
    double tokens_{0.0};
    std::chrono::steady_clock::time_point last_refill_{std::chrono::steady_clock::now()};
};

} // namespace harbour
