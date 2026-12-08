#pragma once

#include <cstddef>
#include <span>

#include "crypto/error.hpp"

namespace harbour {

[[nodiscard]] Result<void> FillRandomBytes(std::span<std::byte> out);

} // namespace harbour
