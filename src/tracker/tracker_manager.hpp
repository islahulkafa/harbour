#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "crypto/error.hpp"
#include "platform/thread_pool.hpp"
#include "storage/disk_manager.hpp"
#include "tracker/http_tracker.hpp"

namespace harbour {

struct TrackerAnnounceResult {
    TorrentId torrent_id{0};
    std::string tracker_url;
    Result<TrackerResponse> response;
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

    void RegisterTorrent(TorrentId id, std::vector<std::vector<std::string>> tiers);
    void UnregisterTorrent(TorrentId id);
    void RequestAnnounce(
        TorrentId id,
        TrackerAnnounceRequest req,
        std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)
    );

    [[nodiscard]] std::vector<TrackerAnnounceResult> PopResults();

private:
    WakeCallback wake_callback_;
    std::mutex tiers_mutex_;
    std::unordered_map<TorrentId, std::vector<std::vector<std::string>>> tiers_;
    std::mutex results_mutex_;
    std::vector<TrackerAnnounceResult> results_;
    ThreadPool pool_;
};

} // namespace harbour
