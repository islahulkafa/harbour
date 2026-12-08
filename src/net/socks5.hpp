#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "platform/socket.hpp"
#include "session/settings.hpp"

namespace harbour {

[[nodiscard]] std::vector<std::byte> EncodeSocks5Greeting(bool allow_user_pass);
[[nodiscard]] Result<std::optional<std::uint8_t>> ParseSocks5MethodSelection(
    std::span<const std::byte> data,
    std::size_t& consumed
);

[[nodiscard]] Result<std::vector<std::byte>> EncodeSocks5UserPassAuth(
    std::string_view username,
    std::string_view password
);
[[nodiscard]] Result<bool> ParseSocks5UserPassReply(
    std::span<const std::byte> data,
    std::size_t& consumed
);

[[nodiscard]] Result<std::vector<std::byte>> EncodeSocks5ConnectRequest(
    std::string_view target_host,
    std::uint16_t target_port,
    bool force_domain = false
);
[[nodiscard]] Result<bool> ParseSocks5ConnectReply(
    std::span<const std::byte> data,
    std::size_t& consumed
);

[[nodiscard]] Result<NativeSocket> Socks5ConnectBlocking(
    const ProxySettings& proxy,
    std::string_view target_host,
    std::uint16_t target_port,
    std::chrono::milliseconds timeout
);

} // namespace harbour
