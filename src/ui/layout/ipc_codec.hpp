#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harbour {

inline constexpr std::size_t kMaxIpcPayloadBytes = 65536U;

[[nodiscard]] std::string EncodeIpcArgs(std::span<const std::string> args);
[[nodiscard]] std::vector<std::string> DecodeIpcArgs(std::string_view payload);

} // namespace harbour
