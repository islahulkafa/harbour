#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "crypto/error.hpp"
#include "platform/endpoint.hpp"
#include "platform/socket.hpp"
#include "session/settings.hpp"

namespace harbour {

[[nodiscard]] std::vector<std::byte> EncodeSocks5Greeting(bool allow_user_pass);
[[nodiscard]] Result<std::optional<std::uint8_t>>
ParseSocks5MethodSelection(std::span<const std::byte> data, std::size_t& consumed);

[[nodiscard]] Result<std::vector<std::byte>> EncodeSocks5UserPassAuth(std::string_view username,
                                                                      std::string_view password);
[[nodiscard]] Result<bool> ParseSocks5UserPassReply(std::span<const std::byte> data,
                                                    std::size_t& consumed);

[[nodiscard]] Result<std::vector<std::byte>>
EncodeSocks5ConnectRequest(std::string_view target_host, std::uint16_t target_port,
                           bool force_domain = false);
[[nodiscard]] Result<bool> ParseSocks5ConnectReply(std::span<const std::byte> data,
                                                   std::size_t& consumed);

[[nodiscard]] Result<NativeSocket> Socks5ConnectBlocking(const ProxySettings& proxy,
                                                         std::string_view target_host,
                                                         std::uint16_t target_port,
                                                         std::chrono::milliseconds timeout);

struct Socks5UdpAssociation {
    NativeSocket control_socket;
    Endpoint relay_endpoint;
};

[[nodiscard]] Result<std::vector<std::byte>>
EncodeSocks5UdpAssociateRequest(std::string_view client_host = "0.0.0.0",
                                std::uint16_t client_port = 0);
[[nodiscard]] Result<std::optional<Endpoint>>
ParseSocks5UdpAssociateReply(std::span<const std::byte> data, std::size_t& consumed);
[[nodiscard]] Result<std::vector<std::byte>>
EncodeSocks5UdpDatagram(const Endpoint& target, std::span<const std::byte> payload);
[[nodiscard]] Result<std::pair<Endpoint, std::span<const std::byte>>>
ParseSocks5UdpDatagram(std::span<const std::byte> datagram);
[[nodiscard]] Result<Socks5UdpAssociation>
Socks5UdpAssociateBlocking(const ProxySettings& proxy, std::chrono::milliseconds timeout);

} // namespace harbour
