#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "crypto/error.hpp"
#include "platform/network_interface.hpp"
#include "tracker/http_tracker.hpp"

namespace harbour {

class UdpTrackerCodec {
public:
    [[nodiscard]] static std::array<std::byte, 16>
    BuildConnectRequest(std::uint32_t transaction_id) noexcept;
    [[nodiscard]] static Result<std::uint64_t>
    ParseConnectResponse(std::span<const std::byte> data, std::uint32_t expected_transaction_id);
    [[nodiscard]] static std::array<std::byte, 98>
    BuildAnnounceRequest(std::uint64_t connection_id, std::uint32_t transaction_id,
                         const TrackerAnnounceRequest& req) noexcept;
    [[nodiscard]] static Result<TrackerResponse>
    ParseAnnounceResponse(std::span<const std::byte> data, std::uint32_t expected_transaction_id,
                          bool ipv6 = false);
    [[nodiscard]] static std::vector<std::byte>
    BuildScrapeRequest(std::uint64_t connection_id, std::uint32_t transaction_id,
                       std::span<const InfoHash> info_hashes);
    [[nodiscard]] static Result<std::vector<TrackerScrapeStats>>
    ParseScrapeResponse(std::span<const std::byte> data, std::uint32_t expected_transaction_id,
                        std::size_t expected_count);
};

[[nodiscard]] Result<TrackerResponse>
AnnounceUdpTracker(std::string_view url, const TrackerAnnounceRequest& req,
                   std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
                   const BindConfig* bind_cfg = nullptr, const ProxySettings* proxy = nullptr);

[[nodiscard]] Result<TrackerScrapeStats>
ScrapeUdpTracker(std::string_view url, const InfoHash& info_hash,
                 std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
                 const BindConfig* bind_cfg = nullptr, const ProxySettings* proxy = nullptr);

} // namespace harbour
