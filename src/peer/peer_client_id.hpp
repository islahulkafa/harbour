#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace harbour {

[[nodiscard]] std::string DecodePeerClientName(std::span<const std::byte, 20> peer_id,
                                               std::string_view ext_client_version = {});

} // namespace harbour
