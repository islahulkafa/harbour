#include "tracker/tracker_manager.hpp"

#include <algorithm>
#include <atomic>
#include <unordered_set>

#include "tracker/udp_tracker.hpp"
#include "tracker/url.hpp"

namespace harbour {

TrackerManager::TrackerManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(8U) {}

TrackerManager::~TrackerManager() noexcept {
    stop_requested_.store(true, std::memory_order_relaxed);
    stop_flag_->store(true, std::memory_order_relaxed);
    pool_.Shutdown();
}

void TrackerManager::RegisterTorrent(TorrentId id, std::vector<std::vector<std::string>> tiers,
                                     bool is_private) {
    std::scoped_lock lock(tiers_mutex_);
    tiers_.insert_or_assign(id, TorrentEntry{.tiers = std::move(tiers), .is_private = is_private});
}

void TrackerManager::UnregisterTorrent(TorrentId id) {
    std::scoped_lock lock(tiers_mutex_);
    tiers_.erase(id);
}

void TrackerManager::UpdateNetworkConfig(ProxySettings proxy,
                                         std::shared_ptr<const IpFilter> ip_filter,
                                         bool filter_trackers, BindConfig bind_cfg,
                                         std::optional<std::string> ipv6_hint,
                                         bool anonymous_mode) {
    std::scoped_lock lock(config_mutex_);
    proxy_ = std::move(proxy);
    ip_filter_ = std::move(ip_filter);
    filter_trackers_ = filter_trackers;
    bind_cfg_ = std::move(bind_cfg);
    ipv6_hint_ = std::move(ipv6_hint);
    anonymous_mode_ = anonymous_mode;
}

void TrackerManager::PushResultAndWake(TrackerAnnounceResult result) {
    {
        std::scoped_lock lock(results_mutex_);
        results_.push_back(std::move(result));
    }
    if (wake_callback_) {
        wake_callback_();
    }
}

void TrackerManager::PushScrapeResultAndWake(TrackerScrapeResult result) {
    {
        std::scoped_lock lock(results_mutex_);
        scrape_results_.push_back(std::move(result));
    }
    if (wake_callback_) {
        wake_callback_();
    }
}

Result<TrackerResponse> TrackerManager::AnnounceSingleUrl(
    const std::string& url, const TrackerAnnounceRequest& req, std::chrono::milliseconds timeout,
    const ProxySettings& proxy, const std::shared_ptr<const IpFilter>& ip_filter,
    bool filter_trackers, const BindConfig& bind_cfg, bool anonymous_mode) {
    if (bind_cfg.IsBlocked()) {
        return MakeError(ErrorCode::NetworkError, "Tracker halted by interface kill-switch");
    }
    const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
    const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
    const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
    auto parsed = ParseUrl(url);
    if (!parsed) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid tracker URL");
    }
    if (parsed->scheme == "http" || parsed->scheme == "https") {
        return AnnounceHttpTracker(url, req, timeout, p_ptr, f_ptr, b_ptr, anonymous_mode);
    }
    if (parsed->scheme == "udp") {
        if (proxy.enabled && proxy.type == ProxyType::Http) {
            return MakeError(ErrorCode::PermissionDenied,
                             "UDP tracker unsupported over HTTP CONNECT proxy");
        }
        if (f_ptr != nullptr) {
            auto eps = ResolveHost(parsed->host, parsed->port);
            if (eps && !eps->empty() &&
                std::all_of(eps->begin(), eps->end(),
                            [&](const Endpoint& ep) { return f_ptr->IsBlocked(ep.ip); })) {
                return MakeError(ErrorCode::PermissionDenied, "Tracker IP blocked by IP filter");
            }
        }
        return AnnounceUdpTracker(url, req, timeout, b_ptr, p_ptr);
    }
    return MakeError(ErrorCode::InvalidArgument, "Unsupported tracker scheme");
}

void TrackerManager::RequestAnnounceUrl(TorrentId id, std::string url, TrackerAnnounceRequest req,
                                        std::chrono::milliseconds timeout) {
    if (url.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    std::optional<std::string> ipv6_hint_copy;
    bool anon_copy = false;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
        ipv6_hint_copy = ipv6_hint_;
        anon_copy = anonymous_mode_;
    }

    if (!proxy_copy.enabled && !bind_copy.IsBlocked() && !req.ipv6_hint.has_value() &&
        ipv6_hint_copy.has_value()) {
        req.ipv6_hint = ipv6_hint_copy;
    }

    pool_.Enqueue([this, id, url = std::move(url), req, timeout, stop_flag = stop_flag_,
                   proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy, bind_cfg = bind_copy,
                   anon = anon_copy]() mutable {
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        auto res =
            AnnounceSingleUrl(url, req, timeout, proxy, ip_filter, filter_trackers, bind_cfg, anon);
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        PushResultAndWake(TrackerAnnounceResult{
            .torrent_id = id, .tracker_url = std::move(url), .response = std::move(res)});
    });
}

void TrackerManager::RequestAnnounce(TorrentId id, TrackerAnnounceRequest req,
                                     std::chrono::milliseconds timeout) {
    TorrentEntry entry_copy;
    {
        std::scoped_lock lock(tiers_mutex_);
        const auto it = tiers_.find(id);
        if (it == tiers_.end() || it->second.tiers.empty()) {
            return;
        }
        entry_copy = it->second;
    }

    if (!entry_copy.is_private) {
        std::unordered_set<std::string> seen;
        std::size_t dispatched = 0U;
        for (const auto& tier : entry_copy.tiers) {
            for (const auto& url : tier) {
                if (dispatched >= 32U) {
                    return;
                }
                if (!url.empty() && seen.insert(url).second) {
                    RequestAnnounceUrl(id, url, req, timeout);
                    ++dispatched;
                }
            }
        }
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    std::optional<std::string> ipv6_hint_copy;
    bool anon_copy = false;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
        ipv6_hint_copy = ipv6_hint_;
        anon_copy = anonymous_mode_;
    }

    if (!proxy_copy.enabled && !bind_copy.IsBlocked() && !req.ipv6_hint.has_value() &&
        ipv6_hint_copy.has_value()) {
        req.ipv6_hint = ipv6_hint_copy;
    }

    pool_.Enqueue([this, id, req, timeout, stop_flag = stop_flag_,
                   tiers = std::move(entry_copy.tiers), proxy = std::move(proxy_copy),
                   ip_filter = std::move(filter_copy), filter_trackers = filter_trackers_copy,
                   bind_cfg = bind_copy, anon = anon_copy]() mutable {
        for (auto& tier : tiers) {
            for (const auto& url : tier) {
                if (stop_flag->load(std::memory_order_relaxed)) {
                    return;
                }
                auto res = AnnounceSingleUrl(url, req, timeout, proxy, ip_filter, filter_trackers,
                                             bind_cfg, anon);
                if (stop_flag->load(std::memory_order_relaxed)) {
                    return;
                }
                const bool ok = res.has_value();
                PushResultAndWake(TrackerAnnounceResult{
                    .torrent_id = id, .tracker_url = url, .response = std::move(res)});
                if (ok) {
                    return;
                }
            }
        }
    });
}

Result<TrackerScrapeStats> TrackerManager::ScrapeSingleUrl(
    const std::string& url, const InfoHash& info_hash, std::chrono::milliseconds timeout,
    const ProxySettings& proxy, const std::shared_ptr<const IpFilter>& ip_filter,
    bool filter_trackers, const BindConfig& bind_cfg, bool anonymous_mode) {
    if (bind_cfg.IsBlocked()) {
        return MakeError(ErrorCode::NetworkError, "Scrape halted by interface kill-switch");
    }
    const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
    const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
    const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
    auto parsed = ParseUrl(url);
    if (!parsed) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid tracker URL");
    }
    if (parsed->scheme == "http" || parsed->scheme == "https") {
        return ScrapeHttpTracker(url, info_hash, timeout, p_ptr, f_ptr, b_ptr, anonymous_mode);
    }
    if (parsed->scheme == "udp") {
        if (proxy.enabled && proxy.type == ProxyType::Http) {
            return MakeError(ErrorCode::PermissionDenied,
                             "UDP scrape unsupported over HTTP CONNECT proxy");
        }
        if (f_ptr != nullptr) {
            auto eps = ResolveHost(parsed->host, parsed->port);
            if (eps && !eps->empty() &&
                std::all_of(eps->begin(), eps->end(),
                            [&](const Endpoint& ep) { return f_ptr->IsBlocked(ep.ip); })) {
                return MakeError(ErrorCode::PermissionDenied, "Tracker IP blocked by IP filter");
            }
        }
        return ScrapeUdpTracker(url, info_hash, timeout, b_ptr, p_ptr);
    }
    return MakeError(ErrorCode::InvalidArgument, "Unsupported tracker scheme");
}

void TrackerManager::RequestScrape(TorrentId id, InfoHash info_hash,
                                   std::chrono::milliseconds timeout) {
    if (stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }
    TorrentEntry entry_copy;
    {
        std::scoped_lock lock(tiers_mutex_);
        const auto it = tiers_.find(id);
        if (it == tiers_.end() || it->second.tiers.empty()) {
            return;
        }
        entry_copy = it->second;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    bool anon_copy = false;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
        anon_copy = anonymous_mode_;
    }

    std::unordered_set<std::string> seen;
    std::size_t dispatched = 0U;
    for (const auto& tier : entry_copy.tiers) {
        for (const auto& url : tier) {
            if (dispatched >= 32U) {
                return;
            }
            if (!url.empty() && seen.insert(url).second) {
                pool_.Enqueue([this, id, url, info_hash, timeout, stop_flag = stop_flag_,
                               proxy = proxy_copy, ip_filter = filter_copy,
                               filter_trackers = filter_trackers_copy, bind_cfg = bind_copy,
                               anon = anon_copy]() mutable {
                    if (stop_flag->load(std::memory_order_relaxed)) {
                        return;
                    }
                    auto res = ScrapeSingleUrl(url, info_hash, timeout, proxy, ip_filter,
                                               filter_trackers, bind_cfg, anon);
                    if (stop_flag->load(std::memory_order_relaxed)) {
                        return;
                    }
                    PushScrapeResultAndWake(TrackerScrapeResult{
                        .torrent_id = id, .tracker_url = std::move(url), .stats = std::move(res)});
                });
                ++dispatched;
            }
        }
    }
}

std::vector<TrackerAnnounceResult> TrackerManager::PopResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<TrackerAnnounceResult> out;
    out.swap(results_);
    return out;
}

std::vector<TrackerScrapeResult> TrackerManager::PopScrapeResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<TrackerScrapeResult> out;
    out.swap(scrape_results_);
    return out;
}

} // namespace harbour
