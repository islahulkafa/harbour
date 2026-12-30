#include "tracker/http_tracker.hpp"

#include <algorithm>
#include <format>

#include "tracker/http_client.hpp"
#include "tracker/tracker_ffi.hpp"
#include "tracker/url.hpp"

namespace harbour {

std::string BuildHttpAnnounceUrl(std::string_view base_url, const TrackerAnnounceRequest& req) {
    const auto request = tracker_ffi::ToFfi(req);
    ffi::ScopedFfiBytes out;
    if (harbour_rs_http_announce_url(tracker_ffi::ByteView(base_url), &request, &out.raw) !=
        HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToString();
}

Result<TrackerResponse> ParseHttpTrackerResponse(std::span<const std::byte> bencode_body) {
    HarbourTrackerResponse response{};
    ffi::ScopedFfiBytes error;
    const auto status =
        harbour_rs_http_tracker_parse(tracker_ffi::ByteView(bencode_body), &response, &error.raw);
    const ffi::ScopedEndpointList peers(response.peers);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return tracker_ffi::FromFfi(response);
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

namespace {

std::optional<std::string> ScrapeUrl(std::string_view announce_url, const std::uint8_t* hash) {
    ffi::ScopedFfiBytes out;
    if (harbour_rs_http_scrape_url(tracker_ffi::ByteView(announce_url), hash, &out.raw) !=
            HARBOUR_FFI_OK ||
        out.raw.len == 0U) {
        return std::nullopt;
    }
    return out.ToString();
}

} // namespace

std::optional<std::string> DeriveHttpScrapeUrl(std::string_view announce_url) {
    return ScrapeUrl(announce_url, nullptr);
}

std::optional<std::string> BuildHttpScrapeUrl(std::string_view announce_url,
                                              const InfoHash& info_hash) {
    return ScrapeUrl(announce_url, reinterpret_cast<const std::uint8_t*>(info_hash.data()));
}

Result<TrackerScrapeStats> ParseHttpScrapeResponse(std::span<const std::byte> bencode_body,
                                                   const InfoHash& info_hash) {
    HarbourScrapeStats out{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_http_scrape_parse(
        tracker_ffi::ByteView(bencode_body),
        reinterpret_cast<const std::uint8_t*>(info_hash.data()), &out, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return tracker_ffi::FromFfi(out);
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
