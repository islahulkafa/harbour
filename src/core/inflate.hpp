#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

inline constexpr std::size_t kDefaultMaxInflateBytes = 16ULL * 1024ULL * 1024ULL;

[[nodiscard]] Result<std::vector<std::byte>>
InflateRaw(std::span<const std::byte> input,
           std::size_t max_output_bytes = kDefaultMaxInflateBytes);

[[nodiscard]] Result<std::vector<std::byte>>
InflateZlib(std::span<const std::byte> input,
            std::size_t max_output_bytes = kDefaultMaxInflateBytes);

[[nodiscard]] Result<std::vector<std::byte>>
InflateGzip(std::span<const std::byte> input,
            std::size_t max_output_bytes = kDefaultMaxInflateBytes);

} // namespace harbour
