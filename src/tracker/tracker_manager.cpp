#include "tracker/tracker_manager.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <thread>

#include "tracker/udp_tracker.hpp"
#include "tracker/url.hpp"

namespace harbour {

TrackerManager::TrackerManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(2U) {}

TrackerManager::~TrackerManager() noexcept {
    stop_requested_.store(true, std::memory_order_relaxed);
    stop_flag_->store(true, std::memory_order_relaxed);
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

void TrackerManager::UpdateNetworkConfig(
    ProxySettings proxy,
    std::shared_ptr<const IpFilter> ip_filter,
    bool filter_trackers
) {
    std::scoped_lock lock(config_mutex_);
    proxy_ = std::move(proxy);
    ip_filter_ = std::move(ip_filter);
    filter_trackers_ = filter_trackers;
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

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
    }

    pool_.Enqueue([this,
                   id,
                   req,
                   timeout,
                   stop_flag = stop_flag_,
                   tiers = std::move(tiers_copy),
                   proxy = std::move(proxy_copy),
                   ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy]() mutable {
        std::string used_url;
        Result<TrackerResponse> final_res = MakeError(ErrorCode::NotFound, "No reachable trackers");
        const ProxySettings* proxy_ptr = proxy.enabled ? &proxy : nullptr;
        const IpFilter* filter_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;

        std::size_t total_trackers = 0;
        for (const auto& t : tiers) {
            total_trackers += t.size();
        }
        const auto per_tracker_timeout =
            (total_trackers > 1U) ? std::min(timeout, std::chrono::milliseconds(2500)) : timeout;

        auto announce_one = [req, per_tracker_timeout, proxy, ip_filter, filter_trackers](
                                const std::string& url
                            ) -> Result<TrackerResponse> {
            const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
            const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
            auto parsed = ParseUrl(url);
            if (!parsed) {
                return MakeError(ErrorCode::InvalidArgument, "Invalid tracker URL");
            }
            if (parsed->scheme == "http" || parsed->scheme == "https") {
                return AnnounceHttpTracker(url, req, per_tracker_timeout, p_ptr, f_ptr);
            }
            if (parsed->scheme == "udp") {
                if (proxy.enabled && proxy.strict_leak_guard) {
                    return MakeError(
                        ErrorCode::PermissionDenied,
                        "UDP tracker blocked by SOCKS5 leak guard"
                    );
                }
                if (f_ptr != nullptr) {
                    auto eps = ResolveHost(parsed->host, parsed->port);
                    if (eps && !eps->empty() &&
                        std::all_of(eps->begin(), eps->end(), [&](const Endpoint& ep) {
                            return f_ptr->IsBlocked(ep.ip);
                        })) {
                        return MakeError(
                            ErrorCode::PermissionDenied,
                            "Tracker IP blocked by IP filter"
                        );
                    }
                }
                return AnnounceUdpTracker(url, req, per_tracker_timeout);
            }
            return MakeError(ErrorCode::InvalidArgument, "Unsupported tracker scheme");
        };
        (void)proxy_ptr;
        (void)filter_ptr;

        struct BatchState {
            std::mutex mtx;
            std::condition_variable cv;
            std::size_t pending{0};
            std::vector<Endpoint> merged_peers;
            std::optional<Result<TrackerResponse>> best_res;
            std::string best_url;
        };

        std::vector<Endpoint> merged_peers;
        for (auto& tier : tiers) {
            if (stop_flag->load(std::memory_order_relaxed)) {
                return;
            }
            if (tier.empty()) {
                continue;
            }
            if (tier.size() == 1U) {
                used_url = tier[0];
                final_res = announce_one(used_url);
                if (final_res.has_value()) {
                    merged_peers.insert(
                        merged_peers.end(), final_res->peers.begin(), final_res->peers.end()
                    );
                }
            } else {
                const std::size_t max_concurrent = std::min<std::size_t>(tier.size(), 24U);
                auto state = std::make_shared<BatchState>();
                state->pending = max_concurrent;
                for (std::size_t idx = 0; idx < max_concurrent; ++idx) {
                    const std::string url = tier[idx];
                    std::thread([state, stop_flag, announce_one, url]() {
                        if (!stop_flag->load(std::memory_order_relaxed)) {
                            auto r = announce_one(url);
                            std::scoped_lock lk(state->mtx);
                            if (r.has_value()) {
                                state->merged_peers.insert(
                                    state->merged_peers.end(), r->peers.begin(), r->peers.end()
                                );
                                const bool better = !state->best_res.has_value() ||
                                    !state->best_res->has_value() ||
                                    r->peers.size() > (*state->best_res)->peers.size() ||
                                    r->seeders > (*state->best_res)->seeders;
                                if (better) {
                                    state->best_url = url;
                                    state->best_res = std::move(r);
                                }
                            } else if (!state->best_res.has_value()) {
                                state->best_url = url;
                                state->best_res = std::move(r);
                            }
                        }
                        {
                            std::scoped_lock lk(state->mtx);
                            if (state->pending > 0U) {
                                --state->pending;
                            }
                        }
                        state->cv.notify_all();
                    }).detach();
                }

                std::unique_lock lk(state->mtx);
                state->cv.wait_for(lk, per_tracker_timeout + std::chrono::milliseconds(500), [&]() {
                    return stop_flag->load(std::memory_order_relaxed) ||
                           state->pending == 0U ||
                           state->merged_peers.size() >= 30U;
                });
                if (stop_flag->load(std::memory_order_relaxed)) {
                    return;
                }
                if (state->best_res.has_value()) {
                    used_url = std::move(state->best_url);
                    final_res = std::move(*state->best_res);
                }
                if (!state->merged_peers.empty()) {
                    merged_peers.insert(
                        merged_peers.end(), state->merged_peers.begin(), state->merged_peers.end()
                    );
                }
            }

            if (final_res.has_value() && !merged_peers.empty()) {
                final_res->peers = std::move(merged_peers);
                const std::size_t found_idx = static_cast<std::size_t>(
                    std::find(tier.begin(), tier.end(), used_url) - tier.begin()
                );
                if (found_idx < tier.size() && found_idx != 0U) {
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
