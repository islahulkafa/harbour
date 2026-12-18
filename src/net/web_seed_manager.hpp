#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct WebSeedPieceResult {
    TorrentId torrent_id{0};
    std::string url;
    std::uint32_t piece{0};
    Result<std::vector<std::byte>> data;
};

[[nodiscard]] std::string ResolveWebSeedUrl(std::string_view base_url, const TorrentMeta& meta,
                                            std::size_t file_index);

class WebSeedManager {
public:
    using WakeCallback = std::function<void()>;

    explicit WebSeedManager(WakeCallback wake_callback);
    ~WebSeedManager() noexcept;

    WebSeedManager(const WebSeedManager&) = delete;
    WebSeedManager& operator=(const WebSeedManager&) = delete;
    WebSeedManager(WebSeedManager&&) = delete;
    WebSeedManager& operator=(WebSeedManager&&) = delete;

    void UpdateNetworkConfig(ProxySettings proxy, std::shared_ptr<const IpFilter> ip_filter,
                             BindConfig bind_cfg = {}, bool anonymous_mode = false);

    void RequestPiece(TorrentId torrent_id, std::string base_url, TorrentMeta meta,
                      std::uint32_t piece,
                      std::chrono::milliseconds timeout = std::chrono::milliseconds(10000));

    [[nodiscard]] std::vector<WebSeedPieceResult> PopResults();
    [[nodiscard]] bool IsUrlCoolingDown(std::string_view base_url) const;

private:
    struct UrlHealth {
        std::uint32_t consecutive_failures{0};
        std::chrono::steady_clock::time_point cooldown_until{};
    };

    WakeCallback wake_callback_;
    std::mutex config_mutex_;
    ProxySettings proxy_{};
    std::shared_ptr<const IpFilter> ip_filter_;
    BindConfig bind_cfg_{};
    bool anonymous_mode_{false};
    mutable std::mutex health_mutex_;
    std::unordered_map<std::string, UrlHealth> url_health_;
    std::mutex results_mutex_;
    std::vector<WebSeedPieceResult> results_;
    ThreadPool pool_;
};

} // namespace harbour
