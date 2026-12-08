#include "tracker/http_tracker.hpp"

#include <cstring>
#include <format>

#include "bencode/bencode.hpp"
#include "tracker/http_client.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string_view EventString(TrackerEvent ev) noexcept {
    switch (ev) {
    case TrackerEvent::Started:
        return "started";
    case TrackerEvent::Stopped:
        return "stopped";
    case TrackerEvent::Completed:
        return "completed";
    case TrackerEvent::None:
        return "";
    }
    return "";
}

void AppendCompactV4(std::string_view raw, std::vector<Endpoint>& peers) {
    for (std::size_t i = 0; i + 6U <= raw.size(); i += 6U) {
        IpAddress::V4Bytes ip{
            static_cast<std::uint8_t>(raw[i]),
            static_cast<std::uint8_t>(raw[i + 1U]),
            static_cast<std::uint8_t>(raw[i + 2U]),
            static_cast<std::uint8_t>(raw[i + 3U])
        };
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 4U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 5U]))
        );
        if (port != 0U) {
            peers.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

void AppendCompactV6(std::string_view raw, std::vector<Endpoint>& peers) {
    for (std::size_t i = 0; i + 18U <= raw.size(); i += 18U) {
        IpAddress::V6Bytes ip{};
        std::memcpy(ip.data(), raw.data() + i, 16U);
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 16U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 17U]))
        );
        if (port != 0U) {
            peers.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

} // namespace

std::string BuildHttpAnnounceUrl(std::string_view base_url, const TrackerAnnounceRequest& req) {
    const char sep = base_url.find('?') == std::string_view::npos ? '?' : '&';
    std::string out = std::format(
        "{}{}info_hash={}&peer_id={}&port={}&uploaded={}&downloaded={}&left={}&compact=1&numwant={}",
        base_url,
        sep,
        PercentEncodeBytes(req.info_hash),
        PercentEncodeBytes(req.peer_id),
        req.port,
        req.uploaded,
        req.downloaded,
        req.left,
        req.numwant
    );
    const std::string_view ev = EventString(req.event);
    if (!ev.empty()) {
        out += std::format("&event={}", ev);
    }
    return out;
}

Result<TrackerResponse> ParseHttpTrackerResponse(std::span<const std::byte> bencode_body) {
    auto decoded = DecodeBencode(bencode_body);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Tracker response is not a Bencode dictionary");
    }

    TrackerResponse resp;
    if (const auto it = dict->find("failure reason"); it != dict->end() && it->second.IsBytes()) {
        resp.failure_reason = *it->second.AsBytes();
        return MakeError(ErrorCode::ProtocolError, std::format("Tracker error: {}", resp.failure_reason));
    }

    if (const auto it = dict->find("interval"); it != dict->end() && it->second.IsInt()) {
        resp.interval_sec = static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("min interval"); it != dict->end() && it->second.IsInt()) {
        resp.min_interval_sec = static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("complete"); it != dict->end() && it->second.IsInt()) {
        resp.seeders = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("incomplete"); it != dict->end() && it->second.IsInt()) {
        resp.leechers = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }

    if (const auto it = dict->find("peers"); it != dict->end()) {
        if (const auto* compact = it->second.AsBytes()) {
            AppendCompactV4(*compact, resp.peers);
        } else if (const auto* list = it->second.AsList()) {
            for (const auto& peer_val : *list) {
                const auto* pd = peer_val.AsDict();
                if (pd == nullptr) continue;
                const auto ip_it = pd->find("ip");
                const auto port_it = pd->find("port");
                if (ip_it == pd->end() || port_it == pd->end() ||
                    !ip_it->second.IsBytes() || !port_it->second.IsInt()) {
                    continue;
                }
                const auto ip = IpAddress::Parse(*ip_it->second.AsBytes());
                const std::int64_t p = *port_it->second.AsInt();
                if (ip.has_value() && p > 0 && p <= 65535) {
                    resp.peers.push_back(Endpoint{*ip, static_cast<std::uint16_t>(p)});
                }
            }
        }
    }
    if (const auto it = dict->find("peers6"); it != dict->end() && it->second.IsBytes()) {
        AppendCompactV6(*it->second.AsBytes(), resp.peers);
    }

    return resp;
}

Result<TrackerResponse> AnnounceHttpTracker(
    std::string_view url,
    const TrackerAnnounceRequest& req,
    std::chrono::milliseconds timeout,
    const ProxySettings* proxy,
    const IpFilter* ip_filter
) {
    const std::string full_url = BuildHttpAnnounceUrl(url, req);
    auto http_resp = HttpClient::Get(full_url, timeout, 3, proxy, ip_filter);
    if (!http_resp) {
        return std::unexpected(http_resp.error());
    }
    if (http_resp->status_code < 200 || http_resp->status_code >= 300) {
        return MakeError(
            ErrorCode::NetworkError,
            std::format("HTTP tracker returned status {}", http_resp->status_code)
        );
    }
    return ParseHttpTrackerResponse(http_resp->body);
}

} // namespace harbour
