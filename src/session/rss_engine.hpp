#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "crypto/error.hpp"
#include "net/ip_filter.hpp"
#include "platform/network_interface.hpp"
#include "platform/thread_pool.hpp"
#include "session/settings.hpp"

namespace harbour {

struct RssArticle {
    std::string guid;
    std::string title;
    std::string torrent_url;
    std::string published;
    std::uint64_t size_bytes{0};
    bool downloaded{false};

    [[nodiscard]] bool operator==(const RssArticle&) const = default;
};

struct RssFeedConfig {
    std::string url;
    std::string name;
    std::uint32_t refresh_minutes{15};
    bool enabled{true};
    std::vector<std::string> seen_guids;

    [[nodiscard]] bool operator==(const RssFeedConfig&) const = default;
};

struct RssRule {
    std::string name;
    bool enabled{true};
    std::string feed_url;
    std::string must_contain;
    std::string must_not_contain;
    bool use_regex{false};
    bool smart_episode_filter{false};
    std::string category;
    std::string save_path;
    bool add_paused{false};
    std::vector<std::string> downloaded_episodes;

    [[nodiscard]] bool operator==(const RssRule&) const = default;
};

struct RssFeedSnapshot {
    std::string url;
    std::string name;
    std::uint32_t refresh_minutes{15};
    bool enabled{true};
    bool updating{false};
    std::string status;
    std::uint64_t error_seq{0};
    std::vector<RssArticle> articles;

    [[nodiscard]] bool operator==(const RssFeedSnapshot&) const = default;
};

struct RssSnapshot {
    std::vector<RssFeedSnapshot> feeds;
    std::vector<RssRule> rules;

    [[nodiscard]] bool operator==(const RssSnapshot&) const = default;
};

struct RssParsedFeed {
    std::string title;
    std::vector<RssArticle> articles;
};

struct RssPersistedState {
    std::vector<RssFeedConfig> feeds;
    std::vector<RssRule> rules;

    [[nodiscard]] bool operator==(const RssPersistedState&) const = default;
};

[[nodiscard]] Result<RssParsedFeed> ParseRssFeedXml(std::string_view xml);
[[nodiscard]] std::optional<std::string> ExtractEpisodeId(std::string_view title);
[[nodiscard]] bool MatchesRssRule(const RssRule& rule, std::string_view feed_url,
                                  const RssArticle& article);

struct RssRulePreviewMatch {
    std::string feed_name;
    std::string title;
    bool downloaded{false};

    [[nodiscard]] bool operator==(const RssRulePreviewMatch&) const = default;
};

struct RssRulePreviewResult {
    std::vector<RssRulePreviewMatch> matches;
    std::size_t total_evaluated{0};
    std::string regex_error;
};

[[nodiscard]] RssRulePreviewResult EvaluateRssRulePreview(const RssRule& draft,
                                                          std::span<const RssFeedSnapshot> feeds);
[[nodiscard]] std::vector<std::byte> EncodeRssState(const RssPersistedState& state);
[[nodiscard]] Result<RssPersistedState> DecodeRssState(std::span<const std::byte> data);

struct RssFetchResult {
    std::string feed_url;
    Result<RssParsedFeed> feed;
};

struct RssTorrentDownloadResult {
    std::string feed_url;
    std::string guid;
    std::string torrent_url;
    std::string content_type;
    std::string category;
    std::string save_path;
    bool add_paused{false};
    Result<std::variant<std::vector<std::byte>, std::string>> target;
};

class RssManager {
public:
    using WakeCallback = std::function<void()>;

    explicit RssManager(WakeCallback wake_callback);
    ~RssManager() noexcept;

    RssManager(const RssManager&) = delete;
    RssManager& operator=(const RssManager&) = delete;
    RssManager(RssManager&&) = delete;
    RssManager& operator=(RssManager&&) = delete;

    void UpdateNetworkConfig(ProxySettings proxy, std::shared_ptr<const IpFilter> ip_filter,
                             bool filter_trackers, BindConfig bind_cfg = {});
    void RequestFeedFetch(std::string feed_url,
                          std::chrono::milliseconds timeout = std::chrono::milliseconds(10000));
    void
    RequestTorrentDownload(std::string feed_url, std::string guid, std::string torrent_url,
                           std::string category, std::string save_path, bool add_paused,
                           std::chrono::milliseconds timeout = std::chrono::milliseconds(10000));

    [[nodiscard]] std::vector<RssFetchResult> PopFetchResults();
    [[nodiscard]] std::vector<RssTorrentDownloadResult> PopDownloadResults();

    void RequestStop() noexcept {
        stop_requested_.store(true, std::memory_order_relaxed);
        stop_flag_->store(true, std::memory_order_relaxed);
    }

private:
    WakeCallback wake_callback_;
    std::mutex config_mutex_;
    ProxySettings proxy_{};
    std::shared_ptr<const IpFilter> ip_filter_;
    bool filter_trackers_{false};
    BindConfig bind_cfg_{};
    std::mutex results_mutex_;
    std::vector<RssFetchResult> fetch_results_;
    std::vector<RssTorrentDownloadResult> download_results_;
    ThreadPool pool_;
    std::atomic<bool> stop_requested_{false};
    std::shared_ptr<std::atomic<bool>> stop_flag_{std::make_shared<std::atomic<bool>>(false)};
};

} // namespace harbour
