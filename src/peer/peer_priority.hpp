#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "platform/endpoint.hpp"

namespace harbour {

[[nodiscard]] std::uint32_t Crc32c(std::span<const std::byte> data) noexcept;

[[nodiscard]] std::uint32_t ComputePeerPriority(const Endpoint& a,
                                                const Endpoint& b) noexcept;

} // namespace harbour
