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
    : settings_(std::move(settings)), global_dl_limiter_(settings_.download_limit_bps),
      global_ul_limiter_(settings_.upload_limit_bps),
      snapshot_(std::make_shared<SessionSnapshot>()) {
    const std::string prefix = "-HB0001-";
    std::memcpy(local_peer_id_.data(), prefix.data(), 8U);
    (void)FillRandomBytes(std::span<std::byte>(local_peer_id_.data() + 8U, 12U));
}

Session::~Session() noexcept { Stop(); }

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

    if (auto l6 = NativeSocket::CreateTcp(true); l6.has_value()) {
        (void)l6->SetIpv6Only(true);
        (void)l6->SetNonBlocking(true);
        (void)l6->SetReuseAddr(true);
        if (l6->Bind(Endpoint{IpAddress::AnyV6(), bound_listen_port_.load()}).has_value() ||
            l6->Bind(Endpoint{IpAddress::AnyV6(), 0}).has_value()) {
            if (l6->Listen(64).has_value()) {
                listener_v6_ = std::move(*l6);
                (void)poller_->Add(listener_v6_->NativeHandle(), PollEvents::Read);
            }
        }
    }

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

    log_.Append(LogLevel::Info, LogCategory::Session,
                std::format("Session started on port {}", bound_listen_port_.load()));
    LoadPersistedState();
    PublishSnapshot();
    reactor_thread_ = std::jthread([this](std::stop_token token) { ReactorLoop(token); });
    return {};
}

void Session::ApplyNetworkSettings() {
    IpFilter combined;
    bool has_rules = false;
    if (settings_.ip_filter.enabled && !settings_.ip_filter.file_path.empty()) {
        if (auto loaded = IpFilter::LoadFromFile(settings_.ip_filter.file_path);
            loaded.has_value()) {
            combined = std::move(*loaded);
            has_rules = !combined.Empty();
        }
    }
    for (const auto& ip_str : settings_.banned_ips) {
        if (auto ip = IpAddress::Parse(ip_str); ip && ip->IsV4()) {
            const auto& b = ip->AsV4();
            const std::uint32_t u = (static_cast<std::uint32_t>(b[0]) << 24U) |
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
        log_.Append(LogLevel::Info, LogCategory::Network,
                    std::format("IP filter active ({} rules)", ip_filter_->RuleCount()));
    } else {
        ip_filter_.reset();
    }

    if (trackers_) {
        trackers_->UpdateNetworkConfig(settings_.proxy, ip_filter_,
                                       settings_.ip_filter.enabled &&
                                           settings_.ip_filter.filter_trackers);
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
        dht_v6_.reset();
        utp_.reset();
        if (udp_socket_.has_value() && poller_.has_value()) {
            (void)poller_->Remove(udp_socket_->NativeHandle());
            udp_socket_.reset();
        }
        if (udp_socket_v6_.has_value() && poller_.has_value()) {
            (void)poller_->Remove(udp_socket_v6_->NativeHandle());
            udp_socket_v6_.reset();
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
        if (!udp_socket_v6_.has_value()) {
            if (auto udp6 = NativeSocket::CreateUdp(true); udp6.has_value()) {
                (void)udp6->SetIpv6Only(true);
                (void)udp6->SetNonBlocking(true);
                (void)udp6->SetReuseAddr(true);
                if (udp6->Bind(Endpoint{IpAddress::AnyV6(), bound_listen_port_.load()})
                        .has_value() ||
                    udp6->Bind(Endpoint{IpAddress::AnyV6(), 0}).has_value()) {
                    udp_socket_v6_ = std::move(*udp6);
                    if (poller_.has_value()) {
                        (void)poller_->Add(udp_socket_v6_->NativeHandle(), PollEvents::Read);
                    }
                }
            }
        }

        auto send_udp = [this](std::span<const std::byte> data, const Endpoint& ep) -> bool {
            if (ep.ip.IsV6()) {
                return udp_socket_v6_.has_value() && udp_socket_v6_->SendTo(data, ep).has_value();
            }
            return udp_socket_.has_value() && udp_socket_->SendTo(data, ep).has_value();
        };

        if (need_utp && !utp_ && (udp_socket_.has_value() || udp_socket_v6_.has_value())) {
            utp_ = std::make_unique<UtpManager>(send_udp);
        } else if (!need_utp && utp_) {
            for (auto& p : pending_inbound_utp_) {
                p->Close();
            }
            pending_inbound_utp_.clear();
            utp_.reset();
        }

        if (need_dht && !dht_ && !dht_v6_ &&
            (udp_socket_.has_value() || udp_socket_v6_.has_value())) {
            auto persisted = LoadDhtState();
            const std::optional<NodeId> saved_id =
                persisted.has_value() ? std::optional<NodeId>(persisted->self_id) : std::nullopt;
            auto on_dht_peers = [this](const InfoHash& hash, std::span<const Endpoint> peers) {
                if (auto* ts = FindTorrentByHash(hash, true); ts != nullptr && !ts->IsPrivate()) {
                    ts->AddCandidatePeers(peers);
                }
            };
            if (udp_socket_.has_value()) {
                dht_ =
                    DhtNode::CreateShared(Endpoint{IpAddress::AnyV4(), bound_listen_port_.load()},
                                          send_udp, on_dht_peers, saved_id);
            }
            if (udp_socket_v6_.has_value()) {
                const std::optional<NodeId> v6_id =
                    dht_ ? std::optional<NodeId>(dht_->SelfId()) : saved_id;
                dht_v6_ =
                    DhtNode::CreateShared(Endpoint{IpAddress::AnyV6(), bound_listen_port_.load()},
                                          send_udp, on_dht_peers, v6_id);
            }
            if (persisted.has_value() && !persisted->nodes.empty()) {
                std::vector<DhtNodeInfo> v4_nodes;
                std::vector<DhtNodeInfo> v6_nodes;
                for (const auto& n : persisted->nodes) {
                    if (n.ep.ip.IsV4()) {
                        v4_nodes.push_back(n);
                    } else {
                        v6_nodes.push_back(n);
                    }
                }
                if (dht_ && !v4_nodes.empty()) {
                    dht_->LoadSeedNodes(v4_nodes);
                }
                if (dht_v6_ && !v6_nodes.empty()) {
                    dht_v6_->LoadSeedNodes(v6_nodes);
                }
            }
            StartDhtBootstrapAsync();
        } else if (!need_dht && (dht_ || dht_v6_)) {
            SaveDhtState();
            dht_.reset();
            dht_v6_.reset();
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
    if (dht_bootstrap_thread_.joinable()) {
        dht_bootstrap_thread_.request_stop();
        dht_bootstrap_thread_.join();
    }
    try {
        SaveAllState();
    } catch (...) {
    }
    for (auto& [_, ts] : torrents_) {
        ts->ShutdownAllPeers();
    }
    torrents_.clear();
    if (metadata_preview_) {
        metadata_preview_->ShutdownAllPeers();
        metadata_preview_.reset();
    }
    pending_inbound_.clear();
    pending_inbound_utp_.clear();
    if (listener_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(listener_->NativeHandle());
    }
    if (listener_v6_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(listener_v6_->NativeHandle());
    }
    if (udp_socket_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(udp_socket_->NativeHandle());
    }
    if (udp_socket_v6_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(udp_socket_v6_->NativeHandle());
    }
    if (lsd_ && poller_.has_value()) {
        (void)poller_->Remove(lsd_->NativeHandle());
    }
    if (port_mapper_) {
        port_mapper_.reset();
    }
    lsd_.reset();
    dht_.reset();
    dht_v6_.reset();
    utp_.reset();
    udp_socket_.reset();
    udp_socket_v6_.reset();
    listener_.reset();
    listener_v6_.reset();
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

Result<TorrentId> Session::AddTorrentBytes(std::span<const std::byte> torrent_bytes,
                                           std::filesystem::path save_path,
                                           std::vector<FilePriority> priorities,
                                           std::string category) {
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
    EnqueueCommand(CmdAddTorrent{.id = id,
                                 .meta = std::move(*meta),
                                 .save_path = std::move(save_path),
                                 .priorities = std::move(priorities),
                                 .category = std::move(category)});
    return id;
}

Result<TorrentId> Session::AddTorrentFile(const std::filesystem::path& torrent_path,
                                          std::filesystem::path save_path,
                                          std::vector<FilePriority> priorities,
                                          std::string category) {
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

Result<TorrentId> Session::AddTorrentMeta(TorrentMeta meta, std::filesystem::path save_path,
                                          std::vector<FilePriority> priorities,
                                          std::string category) {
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
    EnqueueCommand(CmdAddTorrent{.id = id,
                                 .meta = std::move(meta),
                                 .save_path = std::move(save_path),
                                 .priorities = std::move(priorities),
                                 .category = std::move(category)});
    return id;
}

Result<TorrentId> Session::AddMagnet(std::string_view magnet_uri, std::filesystem::path save_path,
                                     std::string category) {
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
    EnqueueCommand(CmdAddMagnet{.id = id,
                                .magnet = std::move(*magnet),
                                .save_path = std::move(save_path),
                                .category = std::move(category)});
    return id;
}

void Session::StartMagnetMetadataPreview(std::string magnet_uri) {
    EnqueueCommand(CmdStartMetadataPreview{std::move(magnet_uri)});
}

void Session::CancelMagnetMetadataPreview() { EnqueueCommand(CmdCancelMetadataPreview{}); }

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
void Session::SetFirstLastPiecePriority(TorrentId id, bool enabled) {
    EnqueueCommand(CmdSetFirstLast{id, enabled});
}
void Session::SetSuperSeeding(TorrentId id, bool enabled) {
    EnqueueCommand(CmdSetSuperSeeding{id, enabled});
}
void Session::RenameTorrent(TorrentId id, std::string new_name) {
    EnqueueCommand(CmdRenameTorrent{id, std::move(new_name)});
}
void Session::RenameTorrentFile(TorrentId id, std::size_t file_index,
                                std::filesystem::path new_relative_path) {
    EnqueueCommand(CmdRenameTorrentFile{id, file_index, std::move(new_relative_path)});
}
Result<std::vector<std::byte>> Session::ExportTorrentBytes(TorrentId id) {
    if (!started_.load()) {
        return MakeError(ErrorCode::Cancelled, "Session is not running");
    }
    auto prom = std::make_shared<std::promise<Result<std::vector<std::byte>>>>();
    auto fut = prom->get_future();
    EnqueueCommand(CmdExportTorrent{id, prom});
    return fut.get();
}
void Session::ForceRecheck(TorrentId id) { EnqueueCommand(CmdForceRecheck{id}); }
void Session::ForceReannounce(TorrentId id) { EnqueueCommand(CmdForceReannounce{id}); }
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
void Session::AddGlobalTag(std::string tag) { EnqueueCommand(CmdAddGlobalTag{std::move(tag)}); }
void Session::RemoveGlobalTag(std::string tag) {
    EnqueueCommand(CmdRemoveGlobalTag{std::move(tag)});
}
void Session::SetTorrentRateLimits(TorrentId id, std::uint64_t download_bps,
                                   std::uint64_t upload_bps) {
    EnqueueCommand(CmdSetRateLimits{id, download_bps, upload_bps});
}
void Session::SetTorrentTrackers(TorrentId id, std::vector<std::vector<std::string>> tiers) {
    EnqueueCommand(CmdSetTrackers{id, std::move(tiers)});
}
void Session::SetTorrentWebSeeds(TorrentId id, std::vector<std::string> urls) {
    EnqueueCommand(CmdSetWebSeeds{id, std::move(urls)});
}
void Session::AddTorrentPeer(TorrentId id, Endpoint ep) { EnqueueCommand(CmdAddPeer{id, ep}); }

void Session::RequestHolepunch(TorrentId id, Endpoint relay, Endpoint target) {
    EnqueueCommand(CmdRequestHolepunch{id, relay, target});
}
void Session::BanPeerIp(std::string ip_str) { EnqueueCommand(CmdBanIp{std::move(ip_str)}); }
void Session::ClearBannedPeers() { EnqueueCommand(CmdClearBannedIps{}); }

void Session::SetAltSpeedEnabled(bool enabled) { EnqueueCommand(CmdSetAltSpeed{enabled}); }

void Session::SetTorrentSeedingOverrides(TorrentId id, double ratio, std::int32_t time_minutes) {
    EnqueueCommand(CmdSetSeedingOverrides{id, ratio, time_minutes});
}

void Session::ForceScrape(TorrentId id) { EnqueueCommand(CmdForceScrape{id}); }

std::vector<CompletionNotice> Session::PopCompletionNotices() {
    std::scoped_lock lock(notices_mutex_);
    std::vector<CompletionNotice> out;
    out.swap(pending_notices_);
    return out;
}

void Session::ApplyEffectiveRateLimits() {
    const bool alt = scheduler_.IsAltSpeedActive();
    const std::uint64_t dl =
        alt ? settings_.alt_speed.download_limit_bps : settings_.download_limit_bps;
    const std::uint64_t ul =
        alt ? settings_.alt_speed.upload_limit_bps : settings_.upload_limit_bps;
    global_dl_limiter_.SetLimitBytesPerSec(dl);
    global_ul_limiter_.SetLimitBytesPerSec(ul);
}

void Session::WireTorrentCallbacks(TorrentSession& ts) {
    ts.SetUtpManager(utp_.get());
    ts.SetWebSeedManager(web_seeds_.get());
    ts.SetIpFilter(ip_filter_, &ip_filter_blocked_count_);
    ts.SetCompletionCallback(
        [this](CompletionNotice notice) { OnTorrentCompleted(std::move(notice)); });
    ts.SetLogCallback([this](LogLevel level, LogCategory category, std::string message) {
        log_.Append(level, category, std::move(message));
    });
}

void Session::OnTorrentCompleted(CompletionNotice notice) {
    log_.Append(LogLevel::Info, LogCategory::Torrent, std::format("Completed: {}", notice.name));
    CompletionHookSettings hook;
    {
        std::scoped_lock lock(settings_mutex_);
        hook = settings_.completion;
    }
    if (hook.run_external_command && !hook.command_template.empty() && cmd_runner_) {
        log_.Append(LogLevel::Info, LogCategory::Automation,
                    std::format("Running completion hook for {}", notice.name));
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

void Session::ClearLog() { EnqueueCommand(CmdClearLog{}); }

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

TorrentSession* Session::FindTorrentByHash(const InfoHash& hash, bool include_preview) {
    for (auto& [_, ts] : torrents_) {
        if (ts->Hash() == hash) {
            return ts.get();
        }
        if (const auto sec = ts->SecondarySwarmHash(); sec.has_value() && *sec == hash) {
            return ts.get();
        }
    }
    if (include_preview && metadata_preview_) {
        if (metadata_preview_->Hash() == hash) {
            return metadata_preview_.get();
        }
        if (const auto sec = metadata_preview_->SecondarySwarmHash();
            sec.has_value() && *sec == hash) {
            return metadata_preview_.get();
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
        const bool can_kind = is_seed ? (active_seed < settings_.queue.max_active_seeds)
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

void Session::AcceptInbound(std::optional<NativeSocket>& listener) {
    while (listener.has_value()) {
        auto acc = listener->Accept();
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
        auto peer =
            std::make_unique<PeerConnection>(next_inbound_id_++, std::move(transport), true);
        (void)poller_->Add(h, PollEvents::Read);
        pending_inbound_.insert_or_assign(h, std::move(peer));
    }
}

void Session::ProcessUdpSocket(std::optional<NativeSocket>& sock, DhtNode* dht_node) {
    if (!sock.has_value()) {
        return;
    }
    std::array<std::byte, 4096> buf{};
    while (true) {
        auto rec = sock->RecvFrom(buf);
        if (!rec || !rec->has_value()) {
            break;
        }
        const auto [len, from] = **rec;
        if (ip_filter_ && ip_filter_->IsBlocked(from.ip)) {
            ip_filter_blocked_count_.fetch_add(1U, std::memory_order_relaxed);
            continue;
        }
        const std::span<const std::byte> pkt(buf.data(), len);
        if (!pkt.empty() && pkt[0] == std::byte{'d'} && dht_node != nullptr) {
            dht_node->HandleDatagram(pkt, from);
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
            auto peer =
                std::make_unique<PeerConnection>(next_inbound_id_++, std::move(transport), true);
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
            auto* target = FindTorrentByHash(peer.RemoteHandshake().info_hash, true);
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
        auto* target = FindTorrentByHash(hs.info_hash, true);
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
            auto* target = FindTorrentByHash(peer.RemoteHandshake().info_hash, true);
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
    next->dht_nodes =
        (dht_ ? dht_->RoutingTableSize() : 0U) + (dht_v6_ ? dht_v6_->RoutingTableSize() : 0U);
    next->proxy_active = settings_.proxy.enabled && !settings_.proxy.host.empty();
    next->ip_filter_rules = ip_filter_ ? ip_filter_->RuleCount() : 0U;
    next->ip_filter_blocked_count = ip_filter_blocked_count_.load(std::memory_order_relaxed);
    next->banned_peer_count = settings_.banned_ips.size();
    next->alt_speed_active = scheduler_.IsAltSpeedActive();
    next->effective_download_limit_bps = global_dl_limiter_.LimitBytesPerSec();
    next->effective_upload_limit_bps = global_ul_limiter_.LimitBytesPerSec();
    if (disk_) {
        next->disk_stats = disk_->GetStats();
    }
    const std::uint64_t log_gen = log_.Generation();
    if (log_gen != cached_log_generation_) {
        cached_log_entries_ = std::make_shared<const std::vector<LogEntry>>(log_.Entries());
        cached_log_generation_ = log_gen;
    }
    next->log_generation = cached_log_generation_;
    next->log_entries = cached_log_entries_;
    if (metadata_preview_ && metadata_preview_->PreviewMeta().has_value()) {
        const std::string h = ToHex(metadata_preview_->Hash());
        if (cached_preview_hash_ != h || !cached_preview_meta_) {
            cached_preview_hash_ = h;
            cached_preview_meta_ =
                std::make_shared<const TorrentMeta>(*metadata_preview_->PreviewMeta());
        }
        next->preview_info_hash_hex = cached_preview_hash_;
        next->preview_meta = cached_preview_meta_;
    }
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

void Session::StartDhtBootstrapAsync() {
    if (dht_bootstrap_thread_.joinable()) {
        dht_bootstrap_thread_.request_stop();
        dht_bootstrap_thread_.join();
    }
    dht_bootstrap_thread_ = std::jthread([this](std::stop_token st) {
        static constexpr std::array<std::pair<std::string_view, std::uint16_t>, 4> kSeeds{{
            {"router.bittorrent.com", 6881},
            {"dht.transmissionbt.com", 6881},
            {"router.utorrent.com", 6881},
            {"dht.aelitis.com", 6881},
        }};
        std::vector<Endpoint> resolved;
        for (const auto& [host, port] : kSeeds) {
            if (st.stop_requested()) {
                return;
            }
            if (auto res = ResolveHost(host, port); res.has_value()) {
                for (const auto& ep : *res) {
                    if (ep.ip.IsV4() || ep.ip.IsV6()) {
                        resolved.push_back(ep);
                    }
                }
            }
        }
        if (resolved.empty() || st.stop_requested()) {
            return;
        }
        {
            std::scoped_lock lk(dht_seeds_mutex_);
            pending_dht_seeds_.insert(pending_dht_seeds_.end(), resolved.begin(), resolved.end());
        }
        if (poller_.has_value()) {
            poller_->WakeUp();
        }
    });
}

void Session::StartDhtLookups(const InfoHash& hash, std::optional<InfoHash> sec_hash) {
    const std::uint16_t lport = bound_listen_port_.load();
    if (dht_) {
        dht_->StartGetPeersLookup(hash, lport, true);
        if (sec_hash.has_value()) {
            dht_->StartGetPeersLookup(*sec_hash, lport, true);
        }
    }
    if (dht_v6_) {
        dht_v6_->StartGetPeersLookup(hash, lport, true);
        if (sec_hash.has_value()) {
            dht_v6_->StartGetPeersLookup(*sec_hash, lport, true);
        }
    }
}

void Session::DrainDhtBootstrapSeeds() {
    std::vector<Endpoint> seeds;
    {
        std::scoped_lock lk(dht_seeds_mutex_);
        if (pending_dht_seeds_.empty()) {
            return;
        }
        seeds.swap(pending_dht_seeds_);
    }
    std::vector<Endpoint> v4;
    std::vector<Endpoint> v6;
    for (const auto& ep : seeds) {
        if (ep.ip.IsV4()) {
            v4.push_back(ep);
        } else {
            v6.push_back(ep);
        }
    }
    if (dht_ && !v4.empty()) {
        dht_->BootstrapFrom(v4);
    }
    if (dht_v6_ && !v6.empty()) {
        dht_v6_->BootstrapFrom(v6);
    }
}

void Session::ReactorLoop(std::stop_token stop_token) {
    auto last_snapshot = std::chrono::steady_clock::now();
    auto last_lsd = last_snapshot - std::chrono::seconds(55);
    auto last_checkpoint = last_snapshot;
    auto last_watch_scan = last_snapshot - std::chrono::seconds(2);
    auto last_sched_eval = last_snapshot;
    auto last_dht_lookup = last_snapshot;

    while (!stop_token.stop_requested()) {
        ProcessCommands();
        DrainDhtBootstrapSeeds();

        const auto disk_comps = disk_->PopCompletions();
        for (const auto& comp : disk_comps) {
            const TorrentId tid = std::visit([](const auto& c) { return c.torrent_id; }, comp);
            if (auto it = torrents_.find(tid); it != torrents_.end()) {
                it->second->OnDiskCompletion(comp);
                if (const auto* mr = std::get_if<DiskMoveResult>(&comp);
                    mr != nullptr && !mr->error.has_value()) {
                    SaveTorrentFiles(*it->second);
                }
            }
        }

        const auto tracker_res = trackers_->PopResults();
        for (const auto& res : tracker_res) {
            if (res.torrent_id == 0U && metadata_preview_) {
                metadata_preview_->OnTrackerResult(res);
                continue;
            }
            if (auto it = torrents_.find(res.torrent_id); it != torrents_.end()) {
                if (!res.response) {
                    log_.Append(LogLevel::Warning, LogCategory::Tracker,
                                std::format("{} announce failed ({}): {}", it->second->Name(),
                                            res.tracker_url, res.response.error().message));
                }
                it->second->OnTrackerResult(res);
            }
        }

        const auto scrape_res = trackers_->PopScrapeResults();
        for (const auto& res : scrape_res) {
            if (auto it = torrents_.find(res.torrent_id); it != torrents_.end()) {
                it->second->OnTrackerScrape(res);
                if (!res.stats && res.stats.error().code != ErrorCode::InvalidArgument) {
                    log_.Append(LogLevel::Warning, LogCategory::Tracker,
                                std::format("{} scrape failed ({}): {}", it->second->Name(),
                                            res.tracker_url, res.stats.error().message));
                }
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
                    AcceptInbound(listener_);
                    continue;
                }
                if (listener_v6_.has_value() && ev.handle == listener_v6_->NativeHandle()) {
                    AcceptInbound(listener_v6_);
                    continue;
                }
                if (udp_socket_.has_value() && ev.handle == udp_socket_->NativeHandle()) {
                    ProcessUdpSocket(udp_socket_, dht_.get());
                    continue;
                }
                if (udp_socket_v6_.has_value() && ev.handle == udp_socket_v6_->NativeHandle()) {
                    ProcessUdpSocket(udp_socket_v6_, dht_v6_.get());
                    continue;
                }
                if (lsd_ && ev.handle == lsd_->NativeHandle()) {
                    for (const auto& [hash, ep] : lsd_->OnReadable()) {
                        if (auto* ts = FindTorrentByHash(hash, true);
                            ts != nullptr && !ts->IsPrivate()) {
                            ts->AddCandidatePeers({&ep, 1});
                        }
                    }
                    continue;
                }
                if (pending_inbound_.contains(ev.handle)) {
                    ProcessPendingInbound(ev.handle, ev.events);
                    continue;
                }
                if (metadata_preview_ && metadata_preview_->OwnsSocket(ev.handle)) {
                    metadata_preview_->OnSocketReady(ev.handle, ev.events, lport);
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
        if (dht_v6_) {
            dht_v6_->OnTick(now);
        }
        if ((dht_ || dht_v6_) && now - last_dht_lookup >= std::chrono::seconds(15)) {
            last_dht_lookup = now;
            for (const auto& [_, ts] : torrents_) {
                if (!ts->IsPrivate() && (ts->State() == TorrentState::FetchingMetadata ||
                                         ts->State() == TorrentState::Downloading)) {
                    StartDhtLookups(ts->Hash(), ts->SecondarySwarmHash());
                }
            }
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
        constexpr std::size_t kMaxGlobalHalfOpen = 24U;
        std::size_t active_half_open = pending_inbound_.size();
        for (const auto& [_, ts] : torrents_) {
            active_half_open += ts->HalfOpenCount();
        }
        std::size_t half_open_budget =
            (active_half_open < kMaxGlobalHalfOpen) ? (kMaxGlobalHalfOpen - active_half_open) : 0U;
        for (auto& [_, ts] : torrents_) {
            ts->OnTick(now, lport, global_dl_limiter_, global_ul_limiter_, &half_open_budget);
        }
        if (metadata_preview_ && !metadata_preview_->PreviewMeta().has_value()) {
            metadata_preview_->OnTick(now, lport, global_dl_limiter_, global_ul_limiter_,
                                      &half_open_budget);
            if (metadata_preview_->PreviewMeta().has_value()) {
                PublishSnapshot();
            }
        }
        if (settings_.queue.enabled) {
            RebalanceQueue();
        }

        if (now - last_sched_eval >= std::chrono::seconds(1)) {
            last_sched_eval = now;
            for (auto& [_, ts] : torrents_) {
                ts->MaybeAutoScrape(now);
            }
            if (scheduler_.Evaluate(std::chrono::system_clock::now())) {
                ApplyEffectiveRateLimits();
                log_.Append(LogLevel::Info, LogCategory::Automation,
                            scheduler_.IsAltSpeedActive() ? "Alt-Speed enabled by schedule"
                                                          : "Alt-Speed disabled by schedule");
            }
        }
        if (now - last_watch_scan >= std::chrono::seconds(2)) {
            last_watch_scan = now;
            if (!settings_.watch_folders.empty()) {
                (void)WatchFolderScanner::ScanOnce(
                    settings_.watch_folders,
                    [this](const std::vector<std::byte>& bytes, std::filesystem::path save_path,
                           std::string category) {
                        return AddTorrentBytes(bytes, std::move(save_path), {}, std::move(category))
                            .has_value();
                    });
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
    if (dht_bootstrap_thread_.joinable()) {
        dht_bootstrap_thread_.request_stop();
        dht_bootstrap_thread_.join();
    }
    try {
        SaveAllState();
    } catch (...) {
    }
}

} // namespace harbour
