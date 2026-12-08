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

    void Announce(std::uint16_t listen_port, std::span<const InfoHash> public_hashes);
    [[nodiscard]] std::vector<std::pair<InfoHash, Endpoint>> OnReadable();

    [[nodiscard]] static std::vector<std::byte> BuildAnnouncePacket(
        std::uint16_t listen_port,
        std::span<const InfoHash> hashes,
        std::string_view cookie
    );

    [[nodiscard]] static std::vector<std::pair<InfoHash, Endpoint>> ParseAnnouncePacket(
        std::span<const std::byte> data,
        const IpAddress& source_ip,
        std::string_view local_cookie
    );

private:
    LsdService(NativeSocket socket, std::string cookie);

    NativeSocket socket_;
    std::string cookie_;
};

} // namespace harbour
