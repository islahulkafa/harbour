#pragma once

#include <algorithm>
#include <cstring>

#include "core/rust_ffi.hpp"
#include "tracker/http_tracker.hpp"

namespace harbour::tracker_ffi {

[[nodiscard]] inline HarbourFfiByteView ByteView(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

[[nodiscard]] inline HarbourFfiByteView ByteView(std::string_view bytes) noexcept {
    return ByteView(std::as_bytes(std::span(bytes)));
}

[[nodiscard]] inline HarbourTrackerAnnounce ToFfi(const TrackerAnnounceRequest& request) noexcept {
    HarbourTrackerAnnounce out{};
    std::memcpy(out.info_hash, request.info_hash.data(), request.info_hash.size());
    std::memcpy(out.peer_id, request.peer_id.data(), request.peer_id.size());
    out.port = request.port;
    out.uploaded = request.uploaded;
    out.downloaded = request.downloaded;
    out.left = request.left;
    out.event = static_cast<std::uint8_t>(request.event);
    out.numwant = request.numwant;
    if (request.ipv6_hint) {
        out.ipv6_hint = ByteView(*request.ipv6_hint);
    }
    if (request.ipv4_hint) {
        out.ipv4_hint = ByteView(*request.ipv4_hint);
    }
    return out;
}

[[nodiscard]] inline TrackerResponse FromFfi(const HarbourTrackerResponse& wire) {
    TrackerResponse out;
    out.interval_sec = wire.interval_sec;
    out.min_interval_sec = wire.min_interval_sec;
    out.seeders = wire.seeders;
    out.leechers = wire.leechers;
    out.peers.reserve(wire.peers.len);
    for (std::size_t i = 0; i < wire.peers.len; ++i) {
        const auto& ep = wire.peers.items[i];
        if (ep.ip.is_v6) {
            IpAddress::V6Bytes bytes{};
            std::copy_n(ep.ip.bytes, bytes.size(), bytes.begin());
            out.peers.push_back({IpAddress(bytes), ep.port});
        } else {
            IpAddress::V4Bytes bytes{};
            std::copy_n(ep.ip.bytes, bytes.size(), bytes.begin());
            out.peers.push_back({IpAddress(bytes), ep.port});
        }
    }
    return out;
}

[[nodiscard]] inline TrackerScrapeStats FromFfi(HarbourScrapeStats stats) noexcept {
    return {stats.seeders, stats.leechers, stats.completed};
}

} // namespace harbour::tracker_ffi
