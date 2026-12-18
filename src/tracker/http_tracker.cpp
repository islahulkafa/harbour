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
            static_cast<std::uint8_t>(raw[i]), static_cast<std::uint8_t>(raw[i + 1U]),
            static_cast<std::uint8_t>(raw[i + 2U]), static_cast<std::uint8_t>(raw[i + 3U])};
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 4U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 5U])));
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
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 17U])));
        if (port != 0U) {
            peers.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

} // namespace

std::string BuildHttpAnnounceUrl(std::string_view base_url, const TrackerAnnounceRequest& req) {
    const char sep = base_url.find('?') == std::string_view::npos ? '?' : '&';
    std::string out = std::format("{}{}info_hash={}&peer_id={}&port={}&uploaded={}&downloaded={}&"
                                  "left={}&compact=1&numwant={}",
                                  base_url, sep, PercentEncodeBytes(req.info_hash),
                                  PercentEncodeBytes(req.peer_id), req.port, req.uploaded,
                                  req.downloaded, req.left, req.numwant);
    const std::string_view ev = EventString(req.event);
    if (!ev.empty()) {
        out += std::format("&event={}", ev);
    }
    if (req.ipv6_hint.has_value() && !req.ipv6_hint->empty()) {
        out += std::format("&ipv6={}", PercentEncodeString(*req.ipv6_hint));
    }
    if (req.ipv4_hint.has_value() && !req.ipv4_hint->empty()) {
        out += std::format("&ipv4={}", PercentEncodeString(*req.ipv4_hint));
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
        return MakeError(ErrorCode::ProtocolError,
                         std::format("Tracker error: {}", resp.failure_reason));
    }

    if (const auto it = dict->find("interval"); it != dict->end() && it->second.IsInt()) {
        resp.interval_sec =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("min interval"); it != dict->end() && it->second.IsInt()) {
        resp.min_interval_sec =
            static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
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
                if (pd == nullptr)
                    continue;
                const auto ip_it = pd->find("ip");
                const auto port_it = pd->find("port");
                if (ip_it == pd->end() || port_it == pd->end() || !ip_it->second.IsBytes() ||
                    !port_it->second.IsInt()) {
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

void MergeTrackerResponses(TrackerResponse& base, TrackerResponse&& extra) {
    base.seeders = std::max(base.seeders, extra.seeders);
    base.leechers = std::max(base.leechers, extra.leechers);
    base.interval_sec = std::min(base.interval_sec, extra.interval_sec);
    base.min_interval_sec = std::min(base.min_interval_sec, extra.min_interval_sec);
    for (const auto& ep : extra.peers) {
        if (std::find(base.peers.begin(), base.peers.end(), ep) == base.peers.end()) {
            base.peers.push_back(ep);
        }
    }
}

Result<TrackerResponse> AnnounceHttpTracker(std::string_view url, const TrackerAnnounceRequest& req,
                                            std::chrono::milliseconds timeout,
                                            const ProxySettings* proxy, const IpFilter* ip_filter,
                                            const BindConfig* bind_cfg, bool anonymous_mode) {
    auto single_announce = [&](const TrackerAnnounceRequest& r,
                               AddressFamilyFilter fam) -> Result<TrackerResponse> {
        const std::string full_url = BuildHttpAnnounceUrl(url, r);
        auto http_resp =
            HttpClient::Get(full_url, timeout, 3, proxy, ip_filter, bind_cfg, fam, anonymous_mode);
        if (!http_resp) {
            return std::unexpected(http_resp.error());
        }
        if (http_resp->status_code < 200 || http_resp->status_code >= 300) {
            return MakeError(ErrorCode::NetworkError, std::format("HTTP tracker returned status {}",
                                                                  http_resp->status_code));
        }
        return ParseHttpTrackerResponse(http_resp->body);
    };

    if (proxy != nullptr && proxy->enabled) {
        TrackerAnnounceRequest clean_req = req;
        clean_req.ipv4_hint.reset();
        clean_req.ipv6_hint.reset();
        return single_announce(clean_req, AddressFamilyFilter::Any);
    }

    auto parsed = ParseUrl(url);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    auto endpoints = ResolveHost(parsed->host, parsed->port);
    if (!endpoints || endpoints->empty()) {
        return single_announce(req, AddressFamilyFilter::Any);
    }

    bool has_v4 = false;
    bool has_v6 = false;
    for (const auto& ep : *endpoints) {
        if (bind_cfg != nullptr && bind_cfg->restricted &&
            !bind_cfg->ForFamily(ep.ip.IsV6()).has_value()) {
            continue;
        }
        if (ep.ip.IsV4()) {
            has_v4 = true;
        } else {
            has_v6 = true;
        }
    }

    if (has_v4 && has_v6) {
        TrackerAnnounceRequest req_v4 = req;
        req_v4.ipv4_hint.reset();
        TrackerAnnounceRequest req_v6 = req;
        req_v6.ipv6_hint.reset();
        auto r4 = single_announce(req_v4, AddressFamilyFilter::Ipv4Only);
        auto r6 = single_announce(req_v6, AddressFamilyFilter::Ipv6Only);
        if (r4.has_value() && r6.has_value()) {
            MergeTrackerResponses(*r4, std::move(*r6));
            return r4;
        }
        if (r4.has_value()) {
            return r4;
        }
        if (r6.has_value()) {
            return r6;
        }
        return r4;
    }

    if (has_v6) {
        TrackerAnnounceRequest req_v6 = req;
        req_v6.ipv6_hint.reset();
        return single_announce(req_v6, AddressFamilyFilter::Ipv6Only);
    }
    TrackerAnnounceRequest req_v4 = req;
    req_v4.ipv4_hint.reset();
    return single_announce(req_v4, AddressFamilyFilter::Ipv4Only);
}

std::optional<std::string> DeriveHttpScrapeUrl(std::string_view announce_url) {
    const std::size_t scheme_pos = announce_url.find("://");
    const std::size_t auth_start = (scheme_pos == std::string_view::npos) ? 0U : scheme_pos + 3U;
    const std::size_t path_start = announce_url.find('/', auth_start);
    if (path_start == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t path_end = announce_url.find_first_of("?#", path_start);
    const std::size_t effective_end =
        (path_end == std::string_view::npos) ? announce_url.size() : path_end;
    const std::string_view path = announce_url.substr(path_start, effective_end - path_start);
    const std::size_t last_slash = path.rfind('/');
    if (last_slash == std::string_view::npos) {
        return std::nullopt;
    }
    if (path.substr(last_slash + 1U) != "announce") {
        return std::nullopt;
    }
    const std::size_t announce_offset = path_start + last_slash + 1U;
    std::string out(announce_url.substr(0U, announce_offset));
    out += "scrape";
    out += announce_url.substr(effective_end);
    return out;
}

std::optional<std::string> BuildHttpScrapeUrl(std::string_view announce_url,
                                              const InfoHash& info_hash) {
    auto base = DeriveHttpScrapeUrl(announce_url);
    if (!base.has_value()) {
        return std::nullopt;
    }
    const char sep = base->find('?') == std::string::npos ? '?' : '&';
    return std::format("{}{}info_hash={}", *base, sep, PercentEncodeBytes(info_hash));
}

Result<TrackerScrapeStats> ParseHttpScrapeResponse(std::span<const std::byte> bencode_body,
                                                   const InfoHash& info_hash) {
    auto decoded = DecodeBencode(bencode_body);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Scrape response is not a Bencode dictionary");
    }
    if (const auto it = dict->find("failure reason"); it != dict->end() && it->second.IsBytes()) {
        return MakeError(ErrorCode::ProtocolError,
                         std::format("Tracker scrape error: {}", *it->second.AsBytes()));
    }
    const auto files_it = dict->find("files");
    if (files_it == dict->end() || files_it->second.AsDict() == nullptr) {
        return MakeError(ErrorCode::ParseError, "Scrape response missing 'files' dictionary");
    }
    const auto* files_dict = files_it->second.AsDict();
    const std::string key(reinterpret_cast<const char*>(info_hash.data()), info_hash.size());
    const auto entry_it = files_dict->find(key);
    if (entry_it == files_dict->end() || entry_it->second.AsDict() == nullptr) {
        return MakeError(ErrorCode::NotFound, "Info hash missing from scrape response");
    }
    const auto* entry = entry_it->second.AsDict();
    TrackerScrapeStats stats;
    if (const auto it = entry->find("complete"); it != entry->end() && it->second.IsInt()) {
        stats.seeders = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = entry->find("incomplete"); it != entry->end() && it->second.IsInt()) {
        stats.leechers = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = entry->find("downloaded"); it != entry->end() && it->second.IsInt()) {
        stats.completed =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    return stats;
}

Result<TrackerScrapeStats> ScrapeHttpTracker(std::string_view announce_url,
                                             const InfoHash& info_hash,
                                             std::chrono::milliseconds timeout,
                                             const ProxySettings* proxy, const IpFilter* ip_filter,
                                             const BindConfig* bind_cfg, bool anonymous_mode) {
    auto scrape_url = BuildHttpScrapeUrl(announce_url, info_hash);
    if (!scrape_url.has_value()) {
        return MakeError(ErrorCode::InvalidArgument, "Tracker URL does not support BEP 48 scrape");
    }
    auto http_resp = HttpClient::Get(*scrape_url, timeout, 3, proxy, ip_filter, bind_cfg,
                                     AddressFamilyFilter::Any, anonymous_mode);
    if (!http_resp) {
        return std::unexpected(http_resp.error());
    }
    if (http_resp->status_code < 200 || http_resp->status_code >= 300) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("Tracker scrape returned HTTP {}", http_resp->status_code));
    }
    return ParseHttpScrapeResponse(http_resp->body, info_hash);
}

} // namespace harbour
