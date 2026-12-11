#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crypto/error.hpp"
#include "platform/endpoint.hpp"
#include "platform/socket.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

class LsdService {
public:
    [[nodiscard]] static Result<std::unique_ptr<LsdService>> Create();

    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept {
        return socket_.NativeHandle();
    }
    [[nodiscard]] NativeSocketHandle NativeHandleV6() const noexcept {
        return socket_v6_.IsValid() ? socket_v6_.NativeHandle() : kInvalidSocket;
    }

    void Announce(std::uint16_t listen_port, std::span<const InfoHash> public_hashes);
    [[nodiscard]] std::vector<std::pair<InfoHash, Endpoint>> OnReadable();

    [[nodiscard]] static std::vector<std::byte>
    BuildAnnouncePacket(std::uint16_t listen_port, std::span<const InfoHash> hashes,
                        std::string_view cookie, bool ipv6 = false);

    [[nodiscard]] static std::vector<std::pair<InfoHash, Endpoint>>
    ParseAnnouncePacket(std::span<const std::byte> data, const IpAddress& source_ip,
                        std::string_view local_cookie);

private:
    LsdService(NativeSocket socket, NativeSocket socket_v6, std::string cookie);

    NativeSocket socket_;
    NativeSocket socket_v6_;
    std::string cookie_;
};

} // namespace harbour
