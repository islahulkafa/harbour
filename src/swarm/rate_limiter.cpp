#include "swarm/rate_limiter.hpp"

#include <algorithm>

namespace harbour {

RateLimiter::RateLimiter(std::uint64_t bytes_per_sec) noexcept
    : limit_bps_(bytes_per_sec),
      tokens_(static_cast<double>(bytes_per_sec)) {}

void RateLimiter::SetLimitBytesPerSec(std::uint64_t bytes_per_sec) noexcept {
    limit_bps_ = bytes_per_sec;
    tokens_ = static_cast<double>(bytes_per_sec);
}

void RateLimiter::Reset(std::chrono::steady_clock::time_point now) noexcept {
    last_refill_ = now;
    tokens_ = static_cast<double>(limit_bps_);
}

void RateLimiter::Refill(std::chrono::steady_clock::time_point now) noexcept {
    if (limit_bps_ == 0U) {
        last_refill_ = now;
        return;
    }
    const auto elapsed = std::chrono::duration<double>(now - last_refill_).count();
    if (elapsed > 0.0) {
        tokens_ = std::min(
            static_cast<double>(limit_bps_) * 2.0,
            tokens_ + elapsed * static_cast<double>(limit_bps_)
        );
        last_refill_ = now;
    }
}

std::size_t RateLimiter::TryConsume(std::size_t requested) noexcept {
    if (limit_bps_ == 0U) {
        return requested;
    }
    if (tokens_ < 1.0) {
        return 0U;
    }
    const auto avail = static_cast<std::size_t>(tokens_);
    const std::size_t granted = std::min(requested, avail);
    tokens_ -= static_cast<double>(granted);
    return granted;
}

} // namespace harbour
