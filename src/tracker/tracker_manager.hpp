#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "crypto/error.hpp"
#include "net/ip_filter.hpp"
#include "platform/network_interface.hpp"
#include "platform/thread_pool.hpp"
#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "tracker/http_tracker.hpp"

namespace harbour {

inline constexpr std::string_view kUdpViaHttpProxySkipped =
    "Skipped: UDP unavailable via HTTP proxy";

struct TrackerAnnounceResult {
    TorrentId torrent_id{0};
    std::string tracker_url;
    Result<TrackerResponse> response;
};

struct TrackerScrapeResult {
    TorrentId torrent_id{0};
    std::string tracker_url;
    Result<TrackerScrapeStats> stats;
};

class TrackerManager {
public:
    using WakeCallback = std::function<void()>;

    explicit TrackerManager(WakeCallback wake_callback);
    ~TrackerManager() noexcept;

    TrackerManager(const TrackerManager&) = delete;
    TrackerManager& operator=(const TrackerManager&) = delete;
    TrackerManager(TrackerManager&&) = delete;
    TrackerManager& operator=(TrackerManager&&) = delete;

    void RegisterTorrent(TorrentId id, std::vector<std::vector<std::string>> tiers,
                         bool is_private = false);
    void UnregisterTorrent(TorrentId id);
    void UpdateNetworkConfig(ProxySettings proxy, std::shared_ptr<const IpFilter> ip_filter,
                             bool filter_trackers, BindConfig bind_cfg = {},
                             std::optional<std::string> ipv6_hint = std::nullopt,
                             bool anonymous_mode = false);
    void RequestAnnounce(TorrentId id, TrackerAnnounceRequest req,
                         std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));
    void RequestAnnounceUrl(TorrentId id, std::string url, TrackerAnnounceRequest req,
                            std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));
    void RequestScrape(TorrentId id, InfoHash info_hash,
                       std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

    [[nodiscard]] std::vector<TrackerAnnounceResult> PopResults();
    [[nodiscard]] std::vector<TrackerScrapeResult> PopScrapeResults();
    void RequestStop() noexcept {
        stop_requested_.store(true, std::memory_order_relaxed);
        stop_flag_->store(true, std::memory_order_relaxed);
    }

private:
    struct TorrentEntry {
        std::vector<std::vector<std::string>> tiers;
        bool is_private{false};
    };

    void PushResultAndWake(TrackerAnnounceResult result);
    void PushScrapeResultAndWake(TrackerScrapeResult result);
    [[nodiscard]] Result<TrackerResponse>
    AnnounceSingleUrl(const std::string& url, const TrackerAnnounceRequest& req,
                      std::chrono::milliseconds timeout, const ProxySettings& proxy,
                      const std::shared_ptr<const IpFilter>& ip_filter, bool filter_trackers,
                      const BindConfig& bind_cfg, bool anonymous_mode);
    [[nodiscard]] Result<TrackerScrapeStats>
    ScrapeSingleUrl(const std::string& url, const InfoHash& info_hash,
                    std::chrono::milliseconds timeout, const ProxySettings& proxy,
                    const std::shared_ptr<const IpFilter>& ip_filter, bool filter_trackers,
                    const BindConfig& bind_cfg, bool anonymous_mode);

    WakeCallback wake_callback_;
    std::mutex config_mutex_;
    ProxySettings proxy_{};
    std::shared_ptr<const IpFilter> ip_filter_;
    bool filter_trackers_{false};
    bool anonymous_mode_{false};
    BindConfig bind_cfg_{};
    std::optional<std::string> ipv6_hint_;
    std::mutex tiers_mutex_;
    std::unordered_map<TorrentId, TorrentEntry> tiers_;
    std::mutex results_mutex_;
    std::vector<TrackerAnnounceResult> results_;
    std::vector<TrackerScrapeResult> scrape_results_;
    ThreadPool pool_;
    std::atomic<bool> stop_requested_{false};
    std::shared_ptr<std::atomic<bool>> stop_flag_{std::make_shared<std::atomic<bool>>(false)};
};

} // namespace harbour
