#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "crypto/error.hpp"

namespace harbour {

struct ParsedUrl {
    std::string scheme;
    std::string host;
    std::uint16_t port{0};
    std::string path_and_query;
};

[[nodiscard]] Result<ParsedUrl> ParseUrl(std::string_view url);
[[nodiscard]] std::string ResolveUrlReference(std::string_view base, std::string_view reference);
[[nodiscard]] std::string PercentEncodeBytes(std::span<const std::byte> bytes);
[[nodiscard]] std::string PercentEncodeString(std::string_view text);

} // namespace harbour
