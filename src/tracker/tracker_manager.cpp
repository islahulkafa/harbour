#include "tracker/tracker_manager.hpp"

#include "tracker/udp_tracker.hpp"
#include "tracker/url.hpp"

namespace harbour {

TrackerManager::TrackerManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(2U) {}

TrackerManager::~TrackerManager() noexcept {
    pool_.Shutdown();
}

void TrackerManager::RegisterTorrent(TorrentId id, std::vector<std::vector<std::string>> tiers) {
    std::scoped_lock lock(tiers_mutex_);
    tiers_.insert_or_assign(id, std::move(tiers));
}

void TrackerManager::UnregisterTorrent(TorrentId id) {
    std::scoped_lock lock(tiers_mutex_);
    tiers_.erase(id);
}

void TrackerManager::RequestAnnounce(
    TorrentId id,
    TrackerAnnounceRequest req,
    std::chrono::milliseconds timeout
) {
    std::vector<std::vector<std::string>> tiers_copy;
    {
        std::scoped_lock lock(tiers_mutex_);
        const auto it = tiers_.find(id);
        if (it == tiers_.end() || it->second.empty()) {
            return;
        }
        tiers_copy = it->second;
    }

    pool_.Enqueue([this, id, req, timeout, tiers = std::move(tiers_copy)]() mutable {
        std::string used_url;
        Result<TrackerResponse> final_res = MakeError(ErrorCode::NotFound, "No reachable trackers");

        for (auto& tier : tiers) {
            for (std::size_t idx = 0; idx < tier.size(); ++idx) {
                const std::string& url = tier[idx];
                auto parsed = ParseUrl(url);
                if (!parsed) {
                    continue;
                }
                Result<TrackerResponse> res = MakeError(ErrorCode::InvalidArgument, "Unsupported tracker scheme");
                if (parsed->scheme == "http" || parsed->scheme == "https") {
                    res = AnnounceHttpTracker(url, req, timeout);
                } else if (parsed->scheme == "udp") {
                    res = AnnounceUdpTracker(url, req, timeout);
                }

                used_url = url;
                final_res = std::move(res);
                if (final_res.has_value()) {
                    // BEP 12: move working tracker to front of its tier for future announces
                    if (idx != 0U) {
                        std::scoped_lock lock(tiers_mutex_);
                        if (auto it = tiers_.find(id); it != tiers_.end()) {
                            for (auto& t : it->second) {
                                auto pos = std::ranges::find(t, used_url);
                                if (pos != t.end() && pos != t.begin()) {
                                    std::iter_swap(t.begin(), pos);
                                    break;
                                }
                            }
                        }
                    }
                    break;
                }
            }
            if (final_res.has_value()) {
                break;
            }
        }

        {
            std::scoped_lock lock(results_mutex_);
            results_.push_back(TrackerAnnounceResult{
                .torrent_id = id,
                .tracker_url = std::move(used_url),
                .response = std::move(final_res)
            });
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

std::vector<TrackerAnnounceResult> TrackerManager::PopResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<TrackerAnnounceResult> out;
    out.swap(results_);
    return out;
}

} // namespace harbour
