#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "net/ip_filter.hpp"
#include "platform/endpoint.hpp"
#include "platform/network_interface.hpp"
#include "session/settings.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

enum class TrackerEvent { None, Started, Stopped, Completed };

struct TrackerAnnounceRequest {
    InfoHash info_hash{};
    std::array<std::byte, 20> peer_id{};
    std::uint16_t port{0};
    std::uint64_t uploaded{0};
    std::uint64_t downloaded{0};
    std::uint64_t left{0};
    TrackerEvent event{TrackerEvent::None};
    std::uint32_t numwant{50};
    std::optional<std::string> ipv6_hint;
    std::optional<std::string> ipv4_hint;
};

struct TrackerResponse {
    std::uint32_t interval_sec{1800};
    std::uint32_t min_interval_sec{60};
    std::uint32_t seeders{0};
    std::uint32_t leechers{0};
    std::vector<Endpoint> peers;
    std::string failure_reason;
};

struct TrackerScrapeStats {
    std::uint32_t seeders{0};
    std::uint32_t leechers{0};
    std::uint32_t completed{0};
};

[[nodiscard]] std::string BuildHttpAnnounceUrl(std::string_view base_url,
                                               const TrackerAnnounceRequest& req);

[[nodiscard]] std::optional<std::string> DeriveHttpScrapeUrl(std::string_view announce_url);

[[nodiscard]] std::optional<std::string> BuildHttpScrapeUrl(std::string_view announce_url,
                                                            const InfoHash& info_hash);

[[nodiscard]] Result<TrackerResponse>
ParseHttpTrackerResponse(std::span<const std::byte> bencode_body);

void MergeTrackerResponses(TrackerResponse& base, TrackerResponse&& extra);

[[nodiscard]] Result<TrackerScrapeStats>
ParseHttpScrapeResponse(std::span<const std::byte> bencode_body, const InfoHash& info_hash);

[[nodiscard]] Result<TrackerResponse>
AnnounceHttpTracker(std::string_view url, const TrackerAnnounceRequest& req,
                    std::chrono::milliseconds timeout = std::chrono::milliseconds(10000),
                    const ProxySettings* proxy = nullptr, const IpFilter* ip_filter = nullptr,
                    const BindConfig* bind_cfg = nullptr, bool anonymous_mode = false);

[[nodiscard]] Result<TrackerScrapeStats>
ScrapeHttpTracker(std::string_view announce_url, const InfoHash& info_hash,
                  std::chrono::milliseconds timeout = std::chrono::milliseconds(10000),
                  const ProxySettings* proxy = nullptr, const IpFilter* ip_filter = nullptr,
                  const BindConfig* bind_cfg = nullptr, bool anonymous_mode = false);

} // namespace harbour
