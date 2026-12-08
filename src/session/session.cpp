#include "session/session.hpp"

#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>

#include "bencode/bencode.hpp"
#include "crypto/random.hpp"
#include "net/utp_codec.hpp"
#include "peer/peer_codec.hpp"
#include "peer/tcp_transport.hpp"
#include "peer/utp_transport.hpp"
#include "storage/piece_mapper.hpp"

namespace harbour {

Session::Session(SessionSettings settings)
    : settings_(std::move(settings)),
      global_dl_limiter_(settings_.download_limit_bps),
      global_ul_limiter_(settings_.upload_limit_bps),
      snapshot_(std::make_shared<SessionSnapshot>()) {
    const std::string prefix = "-HB0001-";
    std::memcpy(local_peer_id_.data(), prefix.data(), 8U);
    (void)FillRandomBytes(std::span<std::byte>(local_peer_id_.data() + 8U, 12U));
}

Session::~Session() noexcept {
    Stop();
}

Result<void> Session::Start() {
    if (started_.exchange(true)) {
        return {};
    }

    auto poller_res = Poller::Create();
    if (!poller_res) {
        started_.store(false);
        return std::unexpected(poller_res.error());
    }
    poller_ = std::move(*poller_res);

    auto listener_res = NativeSocket::CreateTcp(false);
    if (!listener_res) {
        started_.store(false);
        return std::unexpected(listener_res.error());
    }
    (void)listener_res->SetNonBlocking(true);
    (void)listener_res->SetReuseAddr(true);
    if (auto b = listener_res->Bind(Endpoint{IpAddress::AnyV4(), settings_.listen_port}); !b) {
        // Fallback to ephemeral port if requested port is busy
        if (auto b2 = listener_res->Bind(Endpoint{IpAddress::AnyV4(), 0}); !b2) {
            started_.store(false);
            return std::unexpected(b2.error());
        }
    }
    if (auto l = listener_res->Listen(64); !l) {
        started_.store(false);
        return std::unexpected(l.error());
    }
    const auto ep = listener_res->LocalEndpoint();
    bound_listen_port_.store(ep ? ep->port : settings_.listen_port);

    listener_ = std::move(*listener_res);
    (void)poller_->Add(listener_->NativeHandle(), PollEvents::Read);

    auto wake_fn = [this]() {
        if (poller_.has_value()) {
            poller_->WakeUp();
        }
    };
    disk_ = std::make_unique<DiskManager>(2U, settings_.disk_cache_bytes, wake_fn);
    trackers_ = std::make_unique<TrackerManager>(wake_fn);
    web_seeds_ = std::make_unique<WebSeedManager>(wake_fn);
    cmd_runner_ = std::make_unique<CompletionCommandRunner>();
    scheduler_.Configure(settings_.alt_speed);
    (void)scheduler_.Evaluate(std::chrono::system_clock::now());

    ApplyNetworkSettings();
    ApplyEffectiveRateLimits();

    LoadPersistedState();
    PublishSnapshot();
    reactor_thread_ = std::jthread([this](std::stop_token token) { ReactorLoop(token); });
    return {};
}

void Session::ApplyNetworkSettings() {
    IpFilter combined;
    bool has_rules = false;
    if (settings_.ip_filter.enabled && !settings_.ip_filter.file_path.empty()) {
        if (auto loaded = IpFilter::LoadFromFile(settings_.ip_filter.file_path); loaded.has_value()) {
            combined = std::move(*loaded);
            has_rules = !combined.Empty();
        }
    }
    for (const auto& ip_str : settings_.banned_ips) {
        if (auto ip = IpAddress::Parse(ip_str); ip && ip->IsV4()) {
            const auto& b = ip->AsV4();
            const std::uint32_t u =
                (static_cast<std::uint32_t>(b[0]) << 24U) |
                (static_cast<std::uint32_t>(b[1]) << 16U) |
                (static_cast<std::uint32_t>(b[2]) << 8U) |
                static_cast<std::uint32_t>(b[3]);
            combined.AddRange(u, u);
            has_rules = true;
        }
    }
    if (has_rules) {
        combined.Finalize();
        ip_filter_ = std::make_shared<const IpFilter>(std::move(combined));
    } else {
        ip_filter_.reset();
    }

    if (trackers_) {
        trackers_->UpdateNetworkConfig(
            settings_.proxy,
            ip_filter_,
            settings_.ip_filter.enabled && settings_.ip_filter.filter_trackers
        );
    }
    if (web_seeds_) {
        web_seeds_->UpdateNetworkConfig(settings_.proxy, ip_filter_);
    }

    const bool leak_guard = settings_.proxy.enabled && settings_.proxy.strict_leak_guard;
    const bool need_utp = !leak_guard && settings_.transport_mode != TransportMode::TcpOnly;
    const bool need_dht = !leak_guard && settings_.enable_dht;
    const bool need_lsd = !leak_guard && settings_.enable_lsd;
    const bool need_upnp = !leak_guard && settings_.enable_port_mapping;

    if (!need_utp && !need_dht) {
        for (auto& p : pending_inbound_utp_) {
            p->Close();
        }
        pending_inbound_utp_.clear();
        dht_.reset();
        utp_.reset();
        if (udp_socket_.has_value() && poller_.has_value()) {
            (void)poller_->Remove(udp_socket_->NativeHandle());
            udp_socket_.reset();
        }
    } else {
        if (!udp_socket_.has_value()) {
            auto udp = NativeSocket::CreateUdp(false);
            if (udp.has_value()) {
                (void)udp->SetNonBlocking(true);
                (void)udp->SetReuseAddr(true);
                if (!udp->Bind(Endpoint{IpAddress::AnyV4(), bound_listen_port_.load()})) {
                    (void)udp->Bind(Endpoint{IpAddress::AnyV4(), 0});
                }
                udp_socket_ = std::move(*udp);
                if (poller_.has_value()) {
                    (void)poller_->Add(udp_socket_->NativeHandle(), PollEvents::Read);
                }
            }
        }

        auto send_udp = [this](std::span<const std::byte> data, const Endpoint& ep) -> bool {
            if (!udp_socket_.has_value()) {
                return false;
            }
            return udp_socket_->SendTo(data, ep).has_value();
        };

        if (need_utp && !utp_ && udp_socket_.has_value()) {
            utp_ = std::make_unique<UtpManager>(send_udp);
        } else if (!need_utp && utp_) {
            for (auto& p : pending_inbound_utp_) {
                p->Close();
            }
            pending_inbound_utp_.clear();
            utp_.reset();
        }

        if (need_dht && !dht_ && udp_socket_.has_value()) {
            dht_ = DhtNode::CreateShared(
                Endpoint{IpAddress::AnyV4(), bound_listen_port_.load()},
                send_udp,
                [this](const InfoHash& hash, std::span<const Endpoint> peers) {
                    if (auto* ts = FindTorrentByHash(hash); ts != nullptr && !ts->IsPrivate()) {
                        ts->AddCandidatePeers(peers);
                    }
                }
            );
            dht_->BootstrapDefaults();
        } else if (!need_dht && dht_) {
            dht_.reset();
        }
    }

    if (need_lsd && !lsd_) {
        if (auto lsd_res = LsdService::Create(); lsd_res.has_value()) {
            lsd_ = std::move(*lsd_res);
            if (poller_.has_value()) {
                (void)poller_->Add(lsd_->NativeHandle(), PollEvents::Read);
            }
        }
    } else if (!need_lsd && lsd_) {
        if (poller_.has_value()) {
            (void)poller_->Remove(lsd_->NativeHandle());
        }
        lsd_.reset();
    }

    if (need_upnp && !port_mapper_) {
        port_mapper_ = std::make_unique<PortMapper>();
        port_mapper_->MapPortAsync(bound_listen_port_.load());
    } else if (!need_upnp && port_mapper_) {
        port_mapper_->UnmapPortAsync(bound_listen_port_.load());
        port_mapper_.reset();
    }

    for (auto& [_, ts] : torrents_) {
        ts->SetUtpManager(utp_.get());
        ts->SetWebSeedManager(web_seeds_.get());
        ts->SetIpFilter(ip_filter_, &ip_filter_blocked_count_);
    }
}

void Session::Stop() noexcept {
    if (!started_.exchange(false)) {
        return;
    }
    if (port_mapper_) {
        port_mapper_->RequestStop();
    }
    if (trackers_) {
        trackers_->RequestStop();
    }
    if (cmd_runner_) {
        cmd_runner_->RequestStop();
    }
    if (reactor_thread_.joinable()) {
        reactor_thread_.request_stop();
        if (poller_.has_value()) {
            poller_->WakeUp();
        }
        reactor_thread_.join();
    }
    try {
        SaveAllState();
    } catch (...) {
    }
    for (auto& [_, ts] : torrents_) {
        ts->ShutdownAllPeers();
    }
    torrents_.clear();
    pending_inbound_.clear();
    pending_inbound_utp_.clear();
    if (listener_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(listener_->NativeHandle());
    }
    if (udp_socket_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(udp_socket_->NativeHandle());
    }
    if (lsd_ && poller_.has_value()) {
        (void)poller_->Remove(lsd_->NativeHandle());
    }
    if (port_mapper_) {
        port_mapper_->UnmapPortAsync(bound_listen_port_.load());
        port_mapper_.reset();
    }
    lsd_.reset();
    dht_.reset();
    utp_.reset();
    udp_socket_.reset();
    listener_.reset();
    web_seeds_.reset();
    trackers_.reset();
    cmd_runner_.reset();
    disk_.reset();
    poller_.reset();
}

void Session::SetSnapshotCallback(std::function<void()> callback) {
    std::scoped_lock lock(snapshot_mutex_);
    snapshot_callback_ = std::move(callback);
}

Result<TorrentId> Session::AddTorrentBytes(
    std::span<const std::byte> torrent_bytes,
    std::filesystem::path save_path,
    std::vector<FilePriority> priorities,
    std::string category
) {
    auto meta = ParseTorrentBytes(torrent_bytes);
    if (!meta) {
        return std::unexpected(meta.error());
    }
    if (save_path.empty()) {
        const auto cur = CurrentSettings();
        if (!category.empty()) {
            for (const auto& cat : cur.categories) {
                if (cat.name == category && !cat.save_path.empty()) {
                    save_path = cat.save_path;
                    break;
                }
            }
        }
        if (save_path.empty()) {
            save_path = cur.download_dir;
        }
    }
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddTorrent{
        .id = id,
        .meta = std::move(*meta),
        .save_path = std::move(save_path),
        .priorities = std::move(priorities),
        .category = std::move(category)
    });
    return id;
}

Result<TorrentId> Session::AddTorrentFile(
    const std::filesystem::path& torrent_path,
    std::filesystem::path save_path,
    std::vector<FilePriority> priorities,
    std::string category
) {
    std::ifstream in(torrent_path, std::ios::binary | std::ios::ate);
    if (!in) {
        return MakeError(ErrorCode::NotFound, "Unable to open .torrent file");
    }
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    if (!in) {
        return MakeError(ErrorCode::IoError, "Failed reading .torrent file");
    }
    return AddTorrentBytes(buf, std::move(save_path), std::move(priorities), std::move(category));
}

Result<TorrentId> Session::AddMagnet(
    std::string_view magnet_uri,
    std::filesystem::path save_path,
    std::string category
) {
    auto magnet = ParseMagnetUri(magnet_uri);
    if (!magnet) {
        return std::unexpected(magnet.error());
    }
    if (save_path.empty()) {
        const auto cur = CurrentSettings();
        if (!category.empty()) {
            for (const auto& cat : cur.categories) {
                if (cat.name == category && !cat.save_path.empty()) {
                    save_path = cat.save_path;
                    break;
                }
            }
        }
        if (save_path.empty()) {
            save_path = cur.download_dir;
        }
    }
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddMagnet{
        .id = id,
        .magnet = std::move(*magnet),
        .save_path = std::move(save_path),
        .category = std::move(category)
    });
    return id;
}

void Session::PauseTorrent(TorrentId id) { EnqueueCommand(CmdPause{id}); }
void Session::ResumeTorrent(TorrentId id) { EnqueueCommand(CmdResume{id}); }
void Session::RemoveTorrent(TorrentId id, bool delete_files) {
    EnqueueCommand(CmdRemove{id, delete_files});
}
void Session::SetFilePriorities(TorrentId id, std::vector<FilePriority> priorities) {
    EnqueueCommand(CmdSetPriorities{id, std::move(priorities)});
}
void Session::SetSequential(TorrentId id, bool sequential) {
    EnqueueCommand(CmdSetSequential{id, sequential});
}
void Session::ForceRecheck(TorrentId id) {
    EnqueueCommand(CmdForceRecheck{id});
}
void Session::ForceReannounce(TorrentId id) {
    EnqueueCommand(CmdForceReannounce{id});
}
void Session::MoveStorage(TorrentId id, std::filesystem::path new_save_path) {
    EnqueueCommand(CmdMoveStorage{id, std::move(new_save_path)});
}
void Session::SetTorrentCategory(TorrentId id, std::string category) {
    EnqueueCommand(CmdSetTorrentCategory{id, std::move(category)});
}
void Session::AddTorrentTag(TorrentId id, std::string tag) {
    EnqueueCommand(CmdAddTorrentTag{id, std::move(tag)});
}
void Session::RemoveTorrentTag(TorrentId id, std::string tag) {
    EnqueueCommand(CmdRemoveTorrentTag{id, std::move(tag)});
}
void Session::MoveTorrentQueue(TorrentId id, QueueMove move) {
    EnqueueCommand(CmdMoveTorrentQueue{id, move});
}
void Session::AddCategory(CategoryConfig category) {
    EnqueueCommand(CmdAddCategory{std::move(category)});
}
void Session::RemoveCategory(std::string name) {
    EnqueueCommand(CmdRemoveCategory{std::move(name)});
}
void Session::AddGlobalTag(std::string tag) {
    EnqueueCommand(CmdAddGlobalTag{std::move(tag)});
}
void Session::RemoveGlobalTag(std::string tag) {
    EnqueueCommand(CmdRemoveGlobalTag{std::move(tag)});
}
void Session::SetTorrentRateLimits(
    TorrentId id,
    std::uint64_t download_bps,
    std::uint64_t upload_bps
) {
    EnqueueCommand(CmdSetRateLimits{id, download_bps, upload_bps});
}
void Session::SetTorrentTrackers(TorrentId id, std::vector<std::vector<std::string>> tiers) {
    EnqueueCommand(CmdSetTrackers{id, std::move(tiers)});
}
void Session::SetTorrentWebSeeds(TorrentId id, std::vector<std::string> urls) {
    EnqueueCommand(CmdSetWebSeeds{id, std::move(urls)});
}
void Session::AddTorrentPeer(TorrentId id, Endpoint ep) {
    EnqueueCommand(CmdAddPeer{id, ep});
}
void Session::BanPeerIp(std::string ip_str) {
    EnqueueCommand(CmdBanIp{std::move(ip_str)});
}
void Session::ClearBannedPeers() {
    EnqueueCommand(CmdClearBannedIps{});
}

void Session::SetAltSpeedEnabled(bool enabled) {
    EnqueueCommand(CmdSetAltSpeed{enabled});
}

void Session::SetTorrentSeedingOverrides(
    TorrentId id,
    double ratio,
    std::int32_t time_minutes
) {
    EnqueueCommand(CmdSetSeedingOverrides{id, ratio, time_minutes});
}

std::vector<CompletionNotice> Session::PopCompletionNotices() {
    std::scoped_lock lock(notices_mutex_);
    std::vector<CompletionNotice> out;
    out.swap(pending_notices_);
    return out;
}

void Session::ApplyEffectiveRateLimits() {
    const bool alt = scheduler_.IsAltSpeedActive();
    const std::uint64_t dl = alt ? settings_.alt_speed.download_limit_bps : settings_.download_limit_bps;
    const std::uint64_t ul = alt ? settings_.alt_speed.upload_limit_bps : settings_.upload_limit_bps;
    global_dl_limiter_.SetLimitBytesPerSec(dl);
    global_ul_limiter_.SetLimitBytesPerSec(ul);
}

void Session::WireTorrentCallbacks(TorrentSession& ts) {
    ts.SetUtpManager(utp_.get());
    ts.SetWebSeedManager(web_seeds_.get());
    ts.SetIpFilter(ip_filter_, &ip_filter_blocked_count_);
    ts.SetCompletionCallback([this](CompletionNotice notice) {
        OnTorrentCompleted(std::move(notice));
    });
}

void Session::OnTorrentCompleted(CompletionNotice notice) {
    CompletionHookSettings hook;
    {
        std::scoped_lock lock(settings_mutex_);
        hook = settings_.completion;
    }
    if (hook.run_external_command && !hook.command_template.empty() && cmd_runner_) {
        cmd_runner_->RunAsync(hook.command_template, notice);
    }
    {
        std::scoped_lock lock(notices_mutex_);
        pending_notices_.push_back(std::move(notice));
    }
}
void Session::UpdateSettings(SessionSettings settings) {
    EnqueueCommand(CmdUpdateSettings{std::move(settings)});
}

std::shared_ptr<const SessionSnapshot> Session::GetSnapshot() const {
    std::scoped_lock lock(snapshot_mutex_);
    return snapshot_;
}

SessionSettings Session::CurrentSettings() const {
    std::scoped_lock lock(settings_mutex_);
    return settings_;
}

void Session::EnqueueCommand(Command cmd) {
    {
        std::scoped_lock lock(cmd_mutex_);
        commands_.push_back(std::move(cmd));
    }
    if (poller_.has_value()) {
        poller_->WakeUp();
    }
}

TorrentSession* Session::FindTorrentByHash(const InfoHash& hash) {
    for (auto& [_, ts] : torrents_) {
        if (ts->Hash() == hash) {
            return ts.get();
        }
        if (const auto sec = ts->SecondarySwarmHash(); sec.has_value() && *sec == hash) {
            return ts.get();
        }
    }
    return nullptr;
}

std::uint32_t Session::NextQueuePosition() const noexcept {
    std::uint32_t max_pos = 0U;
    for (const auto& [_, ts] : torrents_) {
        max_pos = std::max(max_pos, ts->QueuePosition());
    }
    return max_pos + 1U;
}

void Session::RebalanceQueue() {
    std::vector<TorrentSession*> ordered;
    ordered.reserve(torrents_.size());
    for (auto& [_, ts] : torrents_) {
        ordered.push_back(ts.get());
    }
    std::sort(ordered.begin(), ordered.end(), [](const TorrentSession* a, const TorrentSession* b) {
        const std::uint32_t qa = a->QueuePosition() == 0U ? 0xFFFFFFFFU : a->QueuePosition();
        const std::uint32_t qb = b->QueuePosition() == 0U ? 0xFFFFFFFFU : b->QueuePosition();
        if (qa != qb) {
            return qa < qb;
        }
        return a->Id() < b->Id();
    });

    for (std::size_t i = 0; i < ordered.size(); ++i) {
        ordered[i]->SetQueuePosition(static_cast<std::uint32_t>(i + 1U));
    }

    if (!settings_.queue.enabled) {
        for (TorrentSession* ts : ordered) {
            if (ts->State() == TorrentState::Queued) {
                ts->SetQueued(false);
            }
        }
        return;
    }

    std::uint32_t active_dl = 0U;
    std::uint32_t active_seed = 0U;
    std::uint32_t active_total = 0U;
    for (TorrentSession* ts : ordered) {
        if (ts->IsUserPaused() || ts->State() == TorrentState::Paused ||
            ts->State() == TorrentState::Checking || ts->State() == TorrentState::Error) {
            continue;
        }
        const bool is_seed = ts->IsSeedingStage();
        const bool can_total = active_total < settings_.queue.max_active_total;
        const bool can_kind = is_seed
            ? (active_seed < settings_.queue.max_active_seeds)
            : (active_dl < settings_.queue.max_active_downloads);
        if (can_total && can_kind) {
            if (ts->State() == TorrentState::Queued) {
                ts->SetQueued(false);
            }
            ++active_total;
            if (is_seed) {
                ++active_seed;
            } else {
                ++active_dl;
            }
        } else {
            ts->SetQueued(true);
        }
    }
}

void Session::ProcessCommands() {
    std::vector<Command> batch;
    {
        std::scoped_lock lock(cmd_mutex_);
        batch.swap(commands_);
    }

    bool need_rebalance = false;
    for (auto& cmd : batch) {
        if (auto* c = std::get_if<CmdAddTorrent>(&cmd)) {
            if (FindTorrentByHash(c->meta.info_hash) != nullptr) {
                continue;
            }
            const auto tiers = c->meta.tracker_tiers;
            auto ts = std::make_unique<TorrentSession>(
                c->id,
                c->meta.info_hash,
                c->meta.name,
                std::move(c->save_path),
                tiers,
                local_peer_id_,
                settings_,
                *disk_,
                *trackers_,
                *poller_
            );
            WireTorrentCallbacks(*ts);
            ts->SetCategory(std::move(c->category));
            ts->SetQueuePosition(NextQueuePosition());
            ts->InitializeWithMeta(std::move(c->meta), std::move(c->priorities));
            if (dht_ && !ts->IsPrivate()) {
                dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
                if (const auto sec = ts->SecondarySwarmHash(); sec.has_value()) {
                    dht_->StartGetPeersLookup(*sec, bound_listen_port_.load(), true);
                }
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (auto* c = std::get_if<CmdAddMagnet>(&cmd)) {
            if (FindTorrentByHash(c->magnet.info_hash) != nullptr ||
                (c->magnet.info_hash_v2.has_value() &&
                 FindTorrentByHash(TruncateV2InfoHash(*c->magnet.info_hash_v2)) != nullptr)) {
                continue;
            }
            std::vector<std::vector<std::string>> tiers;
            if (!c->magnet.trackers.empty()) {
                tiers.push_back(c->magnet.trackers);
            }
            std::string name = c->magnet.display_name.empty()
                ? ToHex(c->magnet.info_hash)
                : c->magnet.display_name;
            auto ts = std::make_unique<TorrentSession>(
                c->id,
                c->magnet.info_hash,
                std::move(name),
                std::move(c->save_path),
                std::move(tiers),
                local_peer_id_,
                settings_,
                *disk_,
                *trackers_,
                *poller_
            );
            ts->SetSwarmHashes(c->magnet.info_hash_v1, c->magnet.info_hash_v2);
            WireTorrentCallbacks(*ts);
            ts->SetCategory(std::move(c->category));
            ts->SetQueuePosition(NextQueuePosition());
            if (!c->magnet.web_seeds.empty()) {
                ts->SetWebSeeds(c->magnet.web_seeds);
            }
            std::vector<Endpoint> hinted_eps;
            for (const auto& hint : c->magnet.peer_hints) {
                const std::size_t colon = hint.rfind(':');
                if (colon == std::string::npos) continue;
                std::string host = hint.substr(0, colon);
                if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
                    host = host.substr(1, host.size() - 2);
                }
                std::uint16_t port = 0;
                const auto port_sv = std::string_view(hint).substr(colon + 1);
                auto [ptr, ec] = std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), port);
                if (ec == std::errc{} && port > 0U) {
                    if (auto ip = IpAddress::Parse(host); ip.has_value()) {
                        hinted_eps.push_back(Endpoint{*ip, port});
                    }
                }
            }
            ts->AddCandidatePeers(hinted_eps);
            if (dht_) {
                dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
            need_rebalance = true;
        } else if (const auto* c = std::get_if<CmdPause>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Pause();
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdResume>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Resume();
                need_rebalance = true;
            }
        } else if (const auto* c = std::get_if<CmdRemove>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                const InfoHash h = it->second->Hash();
                it->second->ShutdownAllPeers();
                trackers_->UnregisterTorrent(c->id);
                disk_->UnregisterTorrent(c->id);
                if (c->delete_files) {
                    it->second->DeletePayloadFiles();
                }
                torrents_.erase(it);
                DeleteTorrentStateFiles(h);
                need_rebalance = true;
            }
        } else if (auto* c = std::get_if<CmdSetPriorities>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetFilePriorities(std::move(c->priorities));
            }
        } else if (const auto* c = std::get_if<CmdSetSequential>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSequential(c->sequential);
            }
        } else if (const auto* c = std::get_if<CmdForceRecheck>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->ForceRecheck();
            }
        } else if (const auto* c = std::get_if<CmdForceReannounce>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->ForceReannounce(bound_listen_port_.load());
                if (dht_ && !it->second->IsPrivate()) {
                    dht_->StartGetPeersLookup(it->second->Hash(), bound_listen_port_.load(), true);
                }
            }
        } else if (auto* c = std::get_if<CmdMoveStorage>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->MoveStorage(std::move(c->new_save_path));
            }
        } else if (auto* c = std::get_if<CmdSetTorrentCategory>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetCategory(c->category);
                if (!c->category.empty()) {
                    for (const auto& cat : settings_.categories) {
                        if (cat.name == c->category && !cat.save_path.empty() &&
                            cat.save_path != it->second->SavePath()) {
                            it->second->MoveStorage(cat.save_path);
                            break;
                        }
                    }
                }
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdAddTorrentTag>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->AddTag(c->tag);
                if (!c->tag.empty()) {
                    std::scoped_lock lock(settings_mutex_);
                    if (std::ranges::find(settings_.tags, c->tag) == settings_.tags.end()) {
                        settings_.tags.push_back(c->tag);
                    }
                }
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdRemoveTorrentTag>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->RemoveTag(c->tag);
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdMoveTorrentQueue>(&cmd)) {
            std::vector<TorrentSession*> ordered;
            ordered.reserve(torrents_.size());
            for (auto& [_, ts] : torrents_) {
                ordered.push_back(ts.get());
            }
            std::sort(ordered.begin(), ordered.end(), [](const TorrentSession* a, const TorrentSession* b) {
                return a->QueuePosition() < b->QueuePosition();
            });
            auto it = std::ranges::find_if(ordered, [tid = c->id](const TorrentSession* ts) {
                return ts->Id() == tid;
            });
            if (it != ordered.end()) {
                const std::size_t idx = static_cast<std::size_t>(std::distance(ordered.begin(), it));
                if (c->move == QueueMove::Top && idx > 0U) {
                    TorrentSession* ptr = ordered[idx];
                    ordered.erase(ordered.begin() + static_cast<std::ptrdiff_t>(idx));
                    ordered.insert(ordered.begin(), ptr);
                } else if (c->move == QueueMove::Up && idx > 0U) {
                    std::swap(ordered[idx], ordered[idx - 1U]);
                } else if (c->move == QueueMove::Down && idx + 1U < ordered.size()) {
                    std::swap(ordered[idx], ordered[idx + 1U]);
                } else if (c->move == QueueMove::Bottom && idx + 1U < ordered.size()) {
                    TorrentSession* ptr = ordered[idx];
                    ordered.erase(ordered.begin() + static_cast<std::ptrdiff_t>(idx));
                    ordered.push_back(ptr);
                }
                for (std::size_t i = 0; i < ordered.size(); ++i) {
                    ordered[i]->SetQueuePosition(static_cast<std::uint32_t>(i + 1U));
                }
                need_rebalance = true;
            }
        } else if (auto* c = std::get_if<CmdAddCategory>(&cmd)) {
            if (!c->category.name.empty()) {
                std::scoped_lock lock(settings_mutex_);
                auto it = std::ranges::find_if(settings_.categories, [&](const CategoryConfig& existing) {
                    return existing.name == c->category.name;
                });
                if (it != settings_.categories.end()) {
                    it->save_path = std::move(c->category.save_path);
                } else {
                    settings_.categories.push_back(std::move(c->category));
                }
            }
        } else if (const auto* c = std::get_if<CmdRemoveCategory>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                std::erase_if(settings_.categories, [&](const CategoryConfig& cat) {
                    return cat.name == c->name;
                });
            }
            for (auto& [_, ts] : torrents_) {
                if (ts->Category() == c->name) {
                    ts->SetCategory({});
                }
            }
        } else if (auto* c = std::get_if<CmdAddGlobalTag>(&cmd)) {
            if (!c->tag.empty()) {
                std::scoped_lock lock(settings_mutex_);
                if (std::ranges::find(settings_.tags, c->tag) == settings_.tags.end()) {
                    settings_.tags.push_back(std::move(c->tag));
                }
            }
        } else if (const auto* c = std::get_if<CmdRemoveGlobalTag>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                std::erase(settings_.tags, c->tag);
            }
            for (auto& [_, ts] : torrents_) {
                ts->RemoveTag(c->tag);
            }
        } else if (const auto* c = std::get_if<CmdSetRateLimits>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetRateLimits(c->dl_bps, c->ul_bps);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetTrackers>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetTrackers(std::move(c->tiers));
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdSetWebSeeds>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetWebSeeds(std::move(c->urls));
                SaveTorrentFiles(*it->second);
            }
        } else if (const auto* c = std::get_if<CmdAddPeer>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->AddManualPeer(c->ep);
            }
        } else if (const auto* c = std::get_if<CmdBanIp>(&cmd)) {
            if (auto parsed_ip = IpAddress::Parse(c->ip); parsed_ip && parsed_ip->IsV4()) {
                {
                    std::scoped_lock lock(settings_mutex_);
                    if (std::ranges::find(settings_.banned_ips, c->ip) == settings_.banned_ips.end()) {
                        settings_.banned_ips.push_back(c->ip);
                    }
                }
                ApplyNetworkSettings();
                for (auto& [_, ts] : torrents_) {
                    ts->DisconnectPeersByIp(*parsed_ip);
                }
            }
        } else if (std::get_if<CmdClearBannedIps>(&cmd) != nullptr) {
            {
                std::scoped_lock lock(settings_mutex_);
                settings_.banned_ips.clear();
            }
            ApplyNetworkSettings();
        } else if (auto* c = std::get_if<CmdSetAltSpeed>(&cmd)) {
            scheduler_.SetManualOverride(c->enabled);
            {
                std::scoped_lock lock(settings_mutex_);
                settings_.alt_speed.enabled = c->enabled;
            }
            ApplyEffectiveRateLimits();
            PublishSnapshot();
        } else if (auto* c = std::get_if<CmdSetSeedingOverrides>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->SetSeedingOverrides(c->ratio, c->time_min);
                SaveTorrentFiles(*it->second);
            }
        } else if (auto* c = std::get_if<CmdUpdateSettings>(&cmd)) {
            {
                std::scoped_lock lock(settings_mutex_);
                settings_ = std::move(c->settings);
            }
            scheduler_.Configure(settings_.alt_speed);
            (void)scheduler_.Evaluate(std::chrono::system_clock::now());
            ApplyEffectiveRateLimits();
            ApplyNetworkSettings();
            need_rebalance = true;
        }
    }
    if (need_rebalance) {
        RebalanceQueue();
    }
}

void Session::AcceptInbound() {
    while (listener_.has_value()) {
        auto acc = listener_->Accept();
        if (!acc || !acc->has_value()) {
            break;
        }
        auto& [sock, remote_ep] = **acc;
        if (settings_.transport_mode == TransportMode::UtpOnly ||
            (ip_filter_ && ip_filter_->IsBlocked(remote_ep.ip))) {
            if (ip_filter_ && ip_filter_->IsBlocked(remote_ep.ip)) {
                ip_filter_blocked_count_.fetch_add(1U, std::memory_order_relaxed);
            }
            sock.Close();
            continue;
        }
        (void)sock.SetNonBlocking(true);
        const NativeSocketHandle h = sock.NativeHandle();
        auto transport = std::make_unique<TcpTransport>(std::move(sock), remote_ep, true);
        auto peer = std::make_unique<PeerConnection>(
            next_inbound_id_++,
            std::move(transport),
            true
        );
        (void)poller_->Add(h, PollEvents::Read);
        pending_inbound_.insert_or_assign(h, std::move(peer));
    }
}

void Session::ProcessUdpSocket() {
    if (!udp_socket_.has_value()) {
        return;
    }
    std::array<std::byte, 4096> buf{};
    while (true) {
        auto rec = udp_socket_->RecvFrom(buf);
        if (!rec || !rec->has_value()) {
            break;
        }
        const auto [len, from] = **rec;
        if (ip_filter_ && ip_filter_->IsBlocked(from.ip)) {
            ip_filter_blocked_count_.fetch_add(1U, std::memory_order_relaxed);
            continue;
        }
        const std::span<const std::byte> pkt(buf.data(), len);
        if (!pkt.empty() && pkt[0] == std::byte{'d'} && dht_) {
            dht_->HandleDatagram(pkt, from);
        } else if (IsLikelyUtpPacket(pkt) && utp_) {
            utp_->HandleDatagram(pkt, from);
        }
    }
    ProcessAcceptedUtp();
}

void Session::ProcessAcceptedUtp() {
    if (utp_) {
        for (UtpStreamId sid : utp_->PopAccepted()) {
            const Endpoint remote = utp_->RemoteEndpoint(sid);
            if (ip_filter_ && ip_filter_->IsBlocked(remote.ip)) {
                ip_filter_blocked_count_.fetch_add(1U, std::memory_order_relaxed);
                utp_->Release(sid);
                continue;
            }
            auto transport = std::make_unique<UtpTransport>(*utp_, sid, remote);
            auto peer = std::make_unique<PeerConnection>(
                next_inbound_id_++,
                std::move(transport),
                true
            );
            pending_inbound_utp_.push_back(std::move(peer));
        }
    }

    for (auto it = pending_inbound_utp_.begin(); it != pending_inbound_utp_.end();) {
        PeerConnection& peer = **it;
        if (auto rec = peer.PumpRecv(); !rec) {
            peer.Close();
            it = pending_inbound_utp_.erase(it);
            continue;
        }
        const InboundStep step = StepInboundHandshake(peer);
        if (step == InboundStep::Waiting) {
            (void)peer.FlushSend();
            ++it;
        } else if (step == InboundStep::Attached) {
            auto* target = FindTorrentByHash(peer.RemoteHandshake().info_hash);
            if (target == nullptr) {
                peer.Close();
                it = pending_inbound_utp_.erase(it);
                continue;
            }
            auto owned = std::move(*it);
            it = pending_inbound_utp_.erase(it);
            target->AttachInboundPeer(std::move(owned));
        } else {
            peer.Close();
            it = pending_inbound_utp_.erase(it);
        }
    }
}

Session::InboundStep Session::StepInboundHandshake(PeerConnection& peer) {
    const auto rx = peer.RxBuffer();
    if (rx.empty()) {
        return InboundStep::Waiting;
    }

    if (!peer.mse_responder && rx[0] != std::byte{19}) {
        if (settings_.encryption == EncryptionPolicy::Disable) {
            return InboundStep::Failed;
        }
        std::vector<InfoHash> hashes;
        hashes.reserve(torrents_.size() * 2U);
        for (const auto& [_, ts] : torrents_) {
            hashes.push_back(ts->Hash());
            if (const auto sec = ts->SecondarySwarmHash(); sec.has_value()) {
                hashes.push_back(*sec);
            }
        }
        peer.mse_responder = std::make_unique<MseResponder>(std::move(hashes));
        peer.SetState(PeerState::MseHandshaking);
    }

    if (peer.mse_responder) {
        std::vector<std::byte> rx_tmp(rx.begin(), rx.end());
        std::vector<std::byte> tx_out;
        const std::size_t before = rx_tmp.size();
        auto st = peer.mse_responder->Advance(rx_tmp, tx_out);
        if (!st) {
            return InboundStep::Failed;
        }
        peer.ConsumeRx(before - rx_tmp.size());
        if (!tx_out.empty()) {
            peer.QueueRawSend(tx_out);
            (void)peer.FlushSend();
        }
        if (*st != MseState::Established) {
            return InboundStep::Waiting;
        }
        if (peer.mse_responder->UseRc4()) {
            auto [tx_c, rx_c] = peer.mse_responder->TakeCiphers();
            if (!rx_tmp.empty()) {
                peer.ConsumeRx(rx_tmp.size());
                rx_c.ApplyInPlace(rx_tmp);
                peer.PrependRx(rx_tmp);
            }
            peer.EnableEncryption(tx_c, rx_c);
        }
        const auto init_ia = peer.mse_responder->InitialPayload();
        if (!init_ia.empty()) {
            peer.PrependRx(init_ia);
        }
        peer.mse_responder.reset();
        peer.SetState(PeerState::Handshaking);
    } else if (settings_.encryption == EncryptionPolicy::Require) {
        return InboundStep::Failed;
    }

    PeerHandshake hs;
    auto ok = TryDecodeHandshake(peer.RxBuffer(), hs);
    if (!ok) {
        return InboundStep::Failed;
    }
    if (*ok) {
        auto* target = FindTorrentByHash(hs.info_hash);
        if (target == nullptr) {
            return InboundStep::Failed;
        }
        peer.ConsumeRx(kHandshakeSize);
        peer.SetPeerHandshake(hs);
        peer.peer_supports_v2 = hs.SupportsV2();
        peer.negotiated_info_hash = hs.info_hash;
        peer.SetState(PeerState::Active);

        PeerHandshake reply{};
        reply.SetSupportsExtensions(true);
        reply.SetSupportsDht(!target->IsPrivate() && settings_.enable_dht && !dht_);
        reply.SetSupportsV2(target->HasV2());
        reply.info_hash = hs.info_hash;
        reply.peer_id = local_peer_id_;
        peer.QueueRawSend(EncodeHandshake(reply));
        peer.MarkHandshakeSent();
        (void)peer.FlushSend();
        return InboundStep::Attached;
    }
    return InboundStep::Waiting;
}

void Session::ProcessPendingInbound(NativeSocketHandle handle, PollEvents events) {
    const auto it = pending_inbound_.find(handle);
    if (it == pending_inbound_.end()) {
        return;
    }
    PeerConnection& peer = *it->second;
    if (HasEvent(events, PollEvents::Error) || HasEvent(events, PollEvents::HangUp)) {
        (void)poller_->Remove(handle);
        peer.Close();
        pending_inbound_.erase(it);
        return;
    }
    if (HasEvent(events, PollEvents::Read)) {
        if (auto rec = peer.PumpRecv(); !rec) {
            (void)poller_->Remove(handle);
            peer.Close();
            pending_inbound_.erase(it);
            return;
        }
        const InboundStep step = StepInboundHandshake(peer);
        if (step == InboundStep::Failed) {
            (void)poller_->Remove(handle);
            peer.Close();
            pending_inbound_.erase(it);
            return;
        }
        if (step == InboundStep::Attached) {
            auto* target = FindTorrentByHash(peer.RemoteHandshake().info_hash);
            auto owned = std::move(it->second);
            pending_inbound_.erase(it);
            (void)poller_->Remove(handle);
            if (target != nullptr) {
                target->AttachInboundPeer(std::move(owned));
            } else {
                owned->Close();
            }
        }
    }
}

void Session::PublishSnapshot() {
    auto next = std::make_shared<SessionSnapshot>();
    next->listen_port = bound_listen_port_.load();
    next->dht_nodes = dht_ ? dht_->RoutingTableSize() : 0U;
    next->proxy_active = settings_.proxy.enabled && !settings_.proxy.host.empty();
    next->ip_filter_rules = ip_filter_ ? ip_filter_->RuleCount() : 0U;
    next->ip_filter_blocked_count = ip_filter_blocked_count_.load(std::memory_order_relaxed);
    next->banned_peer_count = settings_.banned_ips.size();
    next->alt_speed_active = scheduler_.IsAltSpeedActive();
    next->effective_download_limit_bps = global_dl_limiter_.LimitBytesPerSec();
    next->effective_upload_limit_bps = global_ul_limiter_.LimitBytesPerSec();
    for (const auto& [_, ts] : torrents_) {
        auto snap = ts->BuildSnapshot();
        next->total_download_bps += snap.download_bps;
        next->total_upload_bps += snap.upload_bps;
        next->torrents.push_back(std::move(snap));
    }

    std::function<void()> cb;
    {
        std::scoped_lock lock(snapshot_mutex_);
        snapshot_ = std::move(next);
        cb = snapshot_callback_;
    }
    if (cb) {
        cb();
    }
}

void Session::ReactorLoop(std::stop_token stop_token) {
    auto last_snapshot = std::chrono::steady_clock::now();
    auto last_lsd = last_snapshot - std::chrono::seconds(55);
    auto last_checkpoint = last_snapshot;
    auto last_watch_scan = last_snapshot - std::chrono::seconds(2);
    auto last_sched_eval = last_snapshot;

    while (!stop_token.stop_requested()) {
        ProcessCommands();

        const auto disk_comps = disk_->PopCompletions();
        for (const auto& comp : disk_comps) {
            const TorrentId tid = std::visit([](const auto& c) { return c.torrent_id; }, comp);
            if (auto it = torrents_.find(tid); it != torrents_.end()) {
                it->second->OnDiskCompletion(comp);
                if (const auto* mr = std::get_if<DiskMoveResult>(&comp); mr != nullptr && !mr->error.has_value()) {
                    SaveTorrentFiles(*it->second);
                }
            }
        }

        const auto tracker_res = trackers_->PopResults();
        for (const auto& res : tracker_res) {
            if (auto it = torrents_.find(res.torrent_id); it != torrents_.end()) {
                it->second->OnTrackerResult(res);
            }
        }

        if (web_seeds_) {
            const auto ws_res = web_seeds_->PopResults();
            for (const auto& res : ws_res) {
                if (auto it = torrents_.find(res.torrent_id); it != torrents_.end()) {
                    it->second->OnWebSeedResult(res);
                }
            }
        }

        const auto poll_timeout =
            utp_ ? utp_->SuggestedPollTimeout() : std::chrono::milliseconds(100);
        const auto ready = poller_->Poll(poll_timeout);
        if (ready.has_value()) {
            const std::uint16_t lport = bound_listen_port_.load();
            for (const auto& ev : *ready) {
                if (listener_.has_value() && ev.handle == listener_->NativeHandle()) {
                    AcceptInbound();
                    continue;
                }
                if (udp_socket_.has_value() && ev.handle == udp_socket_->NativeHandle()) {
                    ProcessUdpSocket();
                    continue;
                }
                if (lsd_ && ev.handle == lsd_->NativeHandle()) {
                    for (const auto& [hash, ep] : lsd_->OnReadable()) {
                        if (auto* ts = FindTorrentByHash(hash); ts != nullptr && !ts->IsPrivate()) {
                            ts->AddCandidatePeers({&ep, 1});
                        }
                    }
                    continue;
                }
                if (pending_inbound_.contains(ev.handle)) {
                    ProcessPendingInbound(ev.handle, ev.events);
                    continue;
                }
                for (auto& [_, ts] : torrents_) {
                    if (ts->OwnsSocket(ev.handle)) {
                        ts->OnSocketReady(ev.handle, ev.events, lport);
                        break;
                    }
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        if (utp_) {
            utp_->Tick(now);
            ProcessAcceptedUtp();
        }
        if (dht_) {
            dht_->OnTick(now);
        }
        if (lsd_ && now - last_lsd >= std::chrono::seconds(60)) {
            last_lsd = now;
            std::vector<InfoHash> pub_hashes;
            for (const auto& [_, ts] : torrents_) {
                if (!ts->IsPrivate() && ts->State() != TorrentState::Paused) {
                    pub_hashes.push_back(ts->Hash());
                    if (const auto sec = ts->SecondarySwarmHash(); sec.has_value()) {
                        pub_hashes.push_back(*sec);
                    }
                }
            }
            lsd_->Announce(bound_listen_port_.load(), pub_hashes);
        }
        global_dl_limiter_.Refill(now);
        global_ul_limiter_.Refill(now);
        const std::uint16_t lport = bound_listen_port_.load();
        for (auto& [_, ts] : torrents_) {
            ts->OnTick(now, lport, global_dl_limiter_, global_ul_limiter_);
        }
        if (settings_.queue.enabled) {
            RebalanceQueue();
        }

        if (now - last_sched_eval >= std::chrono::seconds(1)) {
            last_sched_eval = now;
            if (scheduler_.Evaluate(std::chrono::system_clock::now())) {
                ApplyEffectiveRateLimits();
            }
        }
        if (now - last_watch_scan >= std::chrono::seconds(2)) {
            last_watch_scan = now;
            if (!settings_.watch_folders.empty()) {
                (void)WatchFolderScanner::ScanOnce(
                    settings_.watch_folders,
                    [this](
                        const std::vector<std::byte>& bytes,
                        std::filesystem::path save_path,
                        std::string category
                    ) {
                        return AddTorrentBytes(bytes, std::move(save_path), {}, std::move(category))
                            .has_value();
                    }
                );
            }
        }

        if (now - last_snapshot >= std::chrono::milliseconds(200)) {
            PublishSnapshot();
            last_snapshot = now;
        }
        if (now - last_checkpoint >= std::chrono::seconds(60)) {
            try {
        SaveAllState();
    } catch (...) {
    }
            last_checkpoint = now;
        }
    }
}

namespace {

void AtomicWriteBytes(const std::filesystem::path& target, std::span<const std::byte> data) {
    std::error_code ec;
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
    }
    const auto tmp = std::filesystem::path(target.string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) return;
    }
    std::filesystem::rename(tmp, target, ec);
}

std::vector<std::byte> ReadBytesFromFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return in ? buf : std::vector<std::byte>{};
}

bool ValidateResumeAgainstDisk(
    const TorrentMeta& meta,
    const ResumeData& resume,
    const std::filesystem::path& save_path
) {
    if (resume.have_pieces.size() != meta.PieceCount()) {
        return false;
    }
    const PieceMapper mapper(meta);
    bool any_have = false;
    for (std::uint32_t p = 0; p < meta.PieceCount(); ++p) {
        if (!resume.have_pieces[p]) continue;
        any_have = true;
        const auto slices = mapper.MapPieceRange(p, 0U, meta.PieceSize(p));
        for (const auto& s : slices) {
            if (s.is_pad) {
                continue;
            }
            const FilePriority prio = s.file_index < resume.file_priorities.size()
                ? resume.file_priorities[s.file_index]
                : FilePriority::Normal;
            if (prio == FilePriority::Skip) continue;
            std::filesystem::path fpath = save_path / meta.files[s.file_index].relative_path;
            std::error_code ec;
            if (!std::filesystem::exists(fpath, ec) && resume.uses_incomplete_ext) {
                std::filesystem::path inc_path = fpath;
                inc_path += ".!hb";
                if (std::filesystem::exists(inc_path, ec)) {
                    fpath = std::move(inc_path);
                }
            }
            if (!std::filesystem::exists(fpath, ec)) {
                return false;
            }
            const auto fsz = std::filesystem::file_size(fpath, ec);
            if (ec || fsz < s.file_offset + s.length) {
                return false;
            }
        }
    }
    return any_have;
}

std::vector<std::byte> RebuildTorrentFileBytes(const TorrentMeta& meta) {
    auto decoded_info = DecodeBencode(meta.raw_info_bytes);
    if (!decoded_info) return {};
    BencodeDict root;
    if (!meta.tracker_tiers.empty() && !meta.tracker_tiers[0].empty()) {
        root.emplace("announce", BencodeValue{meta.tracker_tiers[0][0]});
    }
    if (!meta.tracker_tiers.empty()) {
        BencodeList alist;
        for (const auto& tier : meta.tracker_tiers) {
            BencodeList tl;
            for (const auto& url : tier) tl.emplace_back(url);
            alist.emplace_back(std::move(tl));
        }
        root.emplace("announce-list", BencodeValue{std::move(alist)});
    }
    if (!meta.piece_layers.empty()) {
        BencodeDict pl;
        for (const auto& [root_hash, layer] : meta.piece_layers) {
            std::string raw;
            raw.reserve(layer.size() * 32U);
            for (const auto& h : layer) {
                raw.append(reinterpret_cast<const char*>(h.data()), 32U);
            }
            pl.emplace(
                std::string(reinterpret_cast<const char*>(root_hash.data()), 32U),
                BencodeValue{std::move(raw)}
            );
        }
        root.emplace("piece layers", BencodeValue{std::move(pl)});
    }
    root.emplace("info", std::move(*decoded_info));
    return EncodeBencode(BencodeValue{std::move(root)});
}

} // namespace

void Session::SaveTorrentFiles(const TorrentSession& ts) {
    if (settings_.state_dir.empty()) {
        return;
    }
    const std::string hex = ToHex(ts.Hash());
    const auto tdir = settings_.state_dir / "torrents";
    AtomicWriteBytes(tdir / (hex + ".resume"), EncodeResumeData(ts.BuildResumeData()));
    if (ts.Meta().has_value()) {
        const auto tpath = tdir / (hex + ".torrent");
        if (!std::filesystem::exists(tpath)) {
            const auto bytes = RebuildTorrentFileBytes(*ts.Meta());
            if (!bytes.empty()) {
                AtomicWriteBytes(tpath, bytes);
            }
        }
    }
}

void Session::DeleteTorrentStateFiles(const InfoHash& hash) {
    if (settings_.state_dir.empty()) {
        return;
    }
    const std::string hex = ToHex(hash);
    const auto tdir = settings_.state_dir / "torrents";
    std::error_code ec;
    std::filesystem::remove(tdir / (hex + ".resume"), ec);
    std::filesystem::remove(tdir / (hex + ".torrent"), ec);
}

void Session::SaveAllState() {
    if (settings_.state_dir.empty()) {
        return;
    }
    AtomicWriteBytes(settings_.state_dir / "settings.dat", EncodeSettings(CurrentSettings()));
    for (const auto& [_, ts] : torrents_) {
        SaveTorrentFiles(*ts);
    }
}

void Session::LoadPersistedState() {
    if (settings_.state_dir.empty()) {
        return;
    }
    const auto tdir = settings_.state_dir / "torrents";
    std::error_code ec;
    if (!std::filesystem::exists(tdir, ec)) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(tdir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".torrent") {
            continue;
        }
        const auto tbytes = ReadBytesFromFile(entry.path());
        auto meta = ParseTorrentBytes(tbytes);
        if (!meta || FindTorrentByHash(meta->info_hash) != nullptr) {
            continue;
        }

        const auto rpath = entry.path().parent_path() / (meta->InfoHashHex() + ".resume");
        std::optional<ResumeData> resume;
        std::filesystem::path save_path = settings_.download_dir;
        std::vector<FilePriority> prios;

        if (std::filesystem::exists(rpath, ec)) {
            const auto rbytes = ReadBytesFromFile(rpath);
            if (auto rdec = DecodeResumeData(rbytes); rdec.has_value()) {
                if (!rdec->save_path.empty()) {
                    save_path = rdec->save_path;
                }
                prios = rdec->file_priorities;
                for (const auto& [root_hash, layer] : rdec->piece_layers) {
                    if (!meta->piece_layers.contains(root_hash)) {
                        meta->piece_layers.emplace(root_hash, layer);
                    }
                }
                if (!ValidateResumeAgainstDisk(*meta, *rdec, save_path)) {
                    rdec->have_pieces.clear();
                }
                resume = std::move(*rdec);
            }
        }

        const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
        const auto tiers = meta->tracker_tiers;
        auto ts = std::make_unique<TorrentSession>(
            id,
            meta->info_hash,
            meta->name,
            std::move(save_path),
            tiers,
            local_peer_id_,
            settings_,
            *disk_,
            *trackers_,
            *poller_
        );
        WireTorrentCallbacks(*ts);
        ts->InitializeWithMeta(std::move(*meta), std::move(prios), std::move(resume));
        if (dht_ && !ts->IsPrivate()) {
            dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
        }
        torrents_.insert_or_assign(id, std::move(ts));
    }
    RebalanceQueue();
}

} // namespace harbour
