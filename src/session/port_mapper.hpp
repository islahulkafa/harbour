#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "crypto/error.hpp"
#include "platform/thread_pool.hpp"

namespace harbour {

struct NatPmpMapping {
    std::uint16_t internal_port{0};
    std::uint16_t external_port{0};
    std::uint32_t lifetime_sec{0};
};

class PortMapper {
public:
    PortMapper();
    ~PortMapper() noexcept;

    PortMapper(const PortMapper&) = delete;
    PortMapper& operator=(const PortMapper&) = delete;
    PortMapper(PortMapper&&) = delete;
    PortMapper& operator=(PortMapper&&) = delete;

    void MapPortAsync(std::uint16_t port);
    void UnmapPortAsync(std::uint16_t port);
    void RequestStop() noexcept { stop_requested_.store(true, std::memory_order_relaxed); }

    [[nodiscard]] static std::array<std::byte, 12> BuildNatPmpMapRequest(
        std::uint16_t internal_port,
        std::uint16_t external_port,
        std::uint32_t lifetime_sec,
        bool tcp
    ) noexcept;

    [[nodiscard]] static Result<NatPmpMapping> ParseNatPmpMapResponse(
        std::span<const std::byte> data
    );

private:
    std::atomic<bool> stop_requested_{false};
    ThreadPool pool_;
};

} // namespace harbour
