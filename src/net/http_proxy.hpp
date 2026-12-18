#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "platform/socket.hpp"
#include "session/settings.hpp"

namespace harbour {

[[nodiscard]] std::string Base64Encode(std::span<const std::byte> data);

[[nodiscard]] Result<std::vector<std::byte>> EncodeHttpConnectRequest(std::string_view target_host,
                                                                      std::uint16_t target_port,
                                                                      std::string_view username,
                                                                      std::string_view password);

[[nodiscard]] Result<std::optional<std::size_t>>
ParseHttpConnectResponse(std::span<const std::byte> data);

[[nodiscard]] Result<NativeSocket> HttpProxyConnectBlocking(const ProxySettings& proxy,
                                                            std::string_view target_host,
                                                            std::uint16_t target_port,
                                                            std::chrono::milliseconds timeout);

} // namespace harbour
