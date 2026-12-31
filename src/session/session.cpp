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
    RegeneratePeerId();
}

void Session::RegeneratePeerId() {
    if (settings_.anonymous_mode) {
        (void)FillRandomBytes(local_peer_id_);
    } else {
        const std::string prefix = "-HB0002-";
        std::memcpy(local_peer_id_.data(), prefix.data(), 8U);
        (void)FillRandomBytes(std::span<std::byte>(local_peer_id_.data() + 8U, 12U));
    }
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

    (void)EvaluateBindInterface();
    if (auto lr = RebuildTcpListeners(); !lr) {
        started_.store(false);
        return std::unexpected(lr.error());
    }

    auto wake_fn = [this]() {
        if (poller_.has_value()) {
            poller_->WakeUp();
        }
    };
    disk_ = std::make_unique<DiskManager>(2U, settings_.disk_cache_bytes, wake_fn);
    trackers_ = std::make_unique<TrackerManager>(wake_fn);
    web_seeds_ = std::make_unique<WebSeedManager>(wake_fn);
    search_.Start(settings_.state_dir);
    rss_ = std::make_unique<RssManager>(wake_fn);
    cmd_runner_ = std::make_unique<CompletionCommandRunner>();
    scheduler_.Configure(settings_.alt_speed);
    (void)scheduler_.Evaluate(std::chrono::system_clock::now());

    ApplyNetworkSettings(true);
    ApplyEffectiveRateLimits();

    log_.Append(LogLevel::Info, LogCategory::Session,
                std::format("Session started on port {}", bound_listen_port_.load()));
    LoadPersistedState();
    PublishSnapshot();
    reactor_thread_ = std::jthread([this](std::stop_token token) { ReactorLoop(token); });
    return {};
}

void Session::SetInterfaceEnumerator(InterfaceEnumerator enumerator) {
    {
        std::scoped_lock lock(iface_enum_mutex_);
        iface_enumerator_ = std::move(enumerator);
    }
    if (poller_.has_value()) {
        poller_->WakeUp();
    }
}

std::vector<NetworkInterfaceInfo> Session::EnumerateCurrentInterfaces() const {
    InterfaceEnumerator custom;
    {
        std::scoped_lock lock(iface_enum_mutex_);
        custom = iface_enumerator_;
    }
    return custom ? custom() : EnumerateNetworkInterfaces();
}

bool Session::EvaluateBindInterface() {
    std::string target_iface;
    {
        std::scoped_lock lock(settings_mutex_);
        target_iface = settings_.bind_interface;
    }
    const auto res = ResolveBoundInterface(target_iface, EnumerateCurrentInterfaces());
    BindConfig next_bind;
    bool next_kill = false;
    if (res.requested) {
        next_bind.restricted = true;
        if (res.available) {
            next_bind.ipv4 = res.ipv4;
            next_bind.ipv6 = res.ipv6;
        } else {
            next_kill = true;
        }
    }
    const bool changed = (next_bind != bind_cfg_ || next_kill != kill_switch_active_);
    const bool was_kill = kill_switch_active_;
    bind_cfg_ = next_bind;
    kill_switch_active_ = next_kill;
    if (next_kill && !was_kill) {
        log_.Append(
            LogLevel::Error, LogCategory::Network,
            std::format("VPN kill-switch engaged: interface '{}' is unavailable", target_iface));
    } else if (!next_kill && was_kill && next_bind.restricted) {
        log_.Append(LogLevel::Info, LogCategory::Network,
                    std::format("VPN interface '{}' recovered", target_iface));
    }
    return changed;
}

Result<void> Session::RebuildTcpListeners() {
    if (listener_.has_value()) {
        if (poller_.has_value()) {
            (void)poller_->Remove(listener_->NativeHandle());
        }
        listener_.reset();
    }
    if (listener_v6_.has_value()) {
        if (poller_.has_value()) {
            (void)poller_->Remove(listener_v6_->NativeHandle());
        }
        listener_v6_.reset();
    }
    if (bind_cfg_.IsBlocked()) {
        bound_listen_port_.store(0);
        return {};
    }

    std::uint16_t req_port = 0;
    {
        std::scoped_lock lock(settings_mutex_);
        req_port = settings_.listen_port;
    }

    if (!bind_cfg_.restricted || bind_cfg_.ipv4.has_value()) {
        const IpAddress bind_ip = bind_cfg_.ipv4.value_or(IpAddress::AnyV4());
        auto listener_res = NativeSocket::CreateTcp(false);
        if (!listener_res) {
            return std::unexpected(listener_res.error());
        }
        (void)listener_res->SetNonBlocking(true);
        (void)listener_res->SetReuseAddr(true);
        if (auto b = listener_res->Bind(Endpoint{bind_ip, req_port}); !b) {
            if (auto b2 = listener_res->Bind(Endpoint{bind_ip, 0}); !b2) {
                return std::unexpected(b2.error());
            }
        }
        if (auto l = listener_res->Listen(64); !l) {
            return std::unexpected(l.error());
        }
        const auto ep = listener_res->LocalEndpoint();
        bound_listen_port_.store(ep ? ep->port : req_port);
        listener_ = std::move(*listener_res);
        if (poller_.has_value()) {
            (void)poller_->Add(listener_->NativeHandle(), PollEvents::Read);
        }
    }

    if (!bind_cfg_.restricted || bind_cfg_.ipv6.has_value()) {
        const IpAddress bind_ip6 = bind_cfg_.ipv6.value_or(IpAddress::AnyV6());
        if (auto l6 = NativeSocket::CreateTcp(true); l6.has_value()) {
            (void)l6->SetIpv6Only(true);
            (void)l6->SetNonBlocking(true);
            (void)l6->SetReuseAddr(true);
            const std::uint16_t target_p =
                bound_listen_port_.load() > 0U ? bound_listen_port_.load() : req_port;
            if (l6->Bind(Endpoint{bind_ip6, target_p}).has_value() ||
                l6->Bind(Endpoint{bind_ip6, 0}).has_value()) {
                if (l6->Listen(64).has_value()) {
                    if (bound_listen_port_.load() == 0U) {
                        const auto ep6 = l6->LocalEndpoint();
                        bound_listen_port_.store(ep6 ? ep6->port : req_port);
                    }
                    listener_v6_ = std::move(*l6);
                    if (poller_.has_value()) {
                        (void)poller_->Add(listener_v6_->NativeHandle(), PollEvents::Read);
                    }
                }
            }
        }
    }
    return {};
}

void Session::ApplyNetworkSettings(bool force_rebind_sockets) {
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
        if (auto ip = IpAddress::Parse(ip_str); ip.has_value()) {
            combined.AddAddress(*ip);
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

    const bool bind_changed = EvaluateBindInterface();
    if (bind_changed && !force_rebind_sockets) {
        (void)RebuildTcpListeners();
    }
    if (bind_changed || force_rebind_sockets) {
        for (auto& [_, p] : pending_inbound_) {
            if (poller_.has_value()) {
                (void)poller_->Remove(p->NativeHandle());
            }
            p->Close();
        }
        pending_inbound_.clear();
        for (auto& p : pending_inbound_utp_) {
            p->Close();
        }
        pending_inbound_utp_.clear();
        if (kill_switch_active_) {
            for (auto& [_, ts] : torrents_) {
                ts->ShutdownAllPeers();
            }
            if (metadata_preview_) {
                metadata_preview_->ShutdownAllPeers();
            }
        }
        if (udp_socket_.has_value()) {
            if (poller_.has_value()) {
                (void)poller_->Remove(udp_socket_->NativeHandle());
            }
            udp_socket_.reset();
        }
        if (udp_socket_v6_.has_value()) {
            if (poller_.has_value()) {
                (void)poller_->Remove(udp_socket_v6_->NativeHandle());
            }
            udp_socket_v6_.reset();
        }
        if (dht_) {
            dht_->SetSiblingNode(nullptr);
        }
        if (dht_v6_) {
            dht_v6_->SetSiblingNode(nullptr);
        }
        dht_.reset();
        dht_v6_.reset();
        utp_.reset();
    }

    if (trackers_) {
        std::optional<std::string> ipv6_hint;
        auto is_global_v6 = [](const IpAddress& ip) noexcept {
            if (!ip.IsV6() || ip == IpAddress::AnyV6() || ip == IpAddress::LoopbackV6()) {
                return false;
            }
            const auto& b = ip.AsV6();
            return !(b[0] == 0xFEU && (b[1] & 0xC0U) == 0x80U);
        };
        if (!settings_.proxy.enabled && !kill_switch_active_) {
            if (bind_cfg_.restricted) {
                if (bind_cfg_.ipv6.has_value() && is_global_v6(*bind_cfg_.ipv6)) {
                    ipv6_hint = bind_cfg_.ipv6->ToString();
                }
            } else {
                for (const auto& iface : EnumerateCurrentInterfaces()) {
                    if (iface.is_up && !iface.is_loopback && iface.ipv6.has_value() &&
                        is_global_v6(*iface.ipv6)) {
                        ipv6_hint = iface.ipv6->ToString();
                        break;
                    }
                }
            }
        }
        trackers_->UpdateNetworkConfig(settings_.proxy, ip_filter_,
                                       settings_.ip_filter.enabled &&
                                           settings_.ip_filter.filter_trackers,
                                       bind_cfg_, std::move(ipv6_hint), settings_.anonymous_mode);
    }
    if (web_seeds_) {
        web_seeds_->UpdateNetworkConfig(settings_.proxy, ip_filter_, bind_cfg_,
                                        settings_.anonymous_mode);
    }
    if (rss_) {
        rss_->UpdateNetworkConfig(
            settings_.proxy, ip_filter_,
            settings_.ip_filter.enabled && settings_.ip_filter.filter_trackers, bind_cfg_);
    }

    const bool leak_guard = settings_.proxy.enabled && settings_.proxy.strict_leak_guard;
    const bool blocked_or_leak = leak_guard || kill_switch_active_;
    const bool need_utp = !blocked_or_leak && settings_.transport_mode != TransportMode::TcpOnly;
    const bool need_dht = !blocked_or_leak && settings_.enable_dht;
    const bool need_lsd = !blocked_or_leak && !bind_cfg_.restricted && !settings_.anonymous_mode &&
                          settings_.enable_lsd;
    const bool need_upnp = !blocked_or_leak && !bind_cfg_.restricted && !settings_.anonymous_mode &&
                           settings_.enable_port_mapping;

    if (!need_utp && !need_dht) {
        for (auto& p : pending_inbound_utp_) {
            p->Close();
        }
        pending_inbound_utp_.clear();
        if (dht_) {
            dht_->SetSiblingNode(nullptr);
        }
        if (dht_v6_) {
            dht_v6_->SetSiblingNode(nullptr);
        }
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
        if (!udp_socket_.has_value() && (!bind_cfg_.restricted || bind_cfg_.ipv4.has_value())) {
            const IpAddress udp_bind = bind_cfg_.ipv4.value_or(IpAddress::AnyV4());
            auto udp = NativeSocket::CreateUdp(false);
            if (udp.has_value()) {
                (void)udp->SetNonBlocking(true);
                (void)udp->SetReuseAddr(true);
                if (!udp->Bind(Endpoint{udp_bind, bound_listen_port_.load()})) {
                    (void)udp->Bind(Endpoint{udp_bind, 0});
                }
                udp_socket_ = std::move(*udp);
                if (poller_.has_value()) {
                    (void)poller_->Add(udp_socket_->NativeHandle(), PollEvents::Read);
                }
            }
        }
        if (!udp_socket_v6_.has_value() && (!bind_cfg_.restricted || bind_cfg_.ipv6.has_value())) {
            const IpAddress udp_bind6 = bind_cfg_.ipv6.value_or(IpAddress::AnyV6());
            if (auto udp6 = NativeSocket::CreateUdp(true); udp6.has_value()) {
                (void)udp6->SetIpv6Only(true);
                (void)udp6->SetNonBlocking(true);
                (void)udp6->SetReuseAddr(true);
                if (udp6->Bind(Endpoint{udp_bind6, bound_listen_port_.load()}).has_value() ||
                    udp6->Bind(Endpoint{udp_bind6, 0}).has_value()) {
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
            auto on_dht_scrape = [this](const InfoHash& hash, std::uint32_t seeders,
                                        std::uint32_t leechers) {
                if (auto* ts = FindTorrentByHash(hash, true); ts != nullptr && !ts->IsPrivate()) {
                    ts->OnDhtScrape(seeders, leechers);
                }
            };
            if (udp_socket_.has_value()) {
                dht_ =
                    DhtNode::CreateShared(Endpoint{IpAddress::AnyV4(), bound_listen_port_.load()},
                                          send_udp, on_dht_peers, saved_id);
                if (dht_) {
                    dht_->SetScrapeCallback(on_dht_scrape);
                }
            }
            if (udp_socket_v6_.has_value()) {
                const std::optional<NodeId> v6_id =
                    dht_ ? std::optional<NodeId>(dht_->SelfId()) : saved_id;
                dht_v6_ =
                    DhtNode::CreateShared(Endpoint{IpAddress::AnyV6(), bound_listen_port_.load()},
                                          send_udp, on_dht_peers, v6_id);
                if (dht_v6_) {
                    dht_v6_->SetScrapeCallback(on_dht_scrape);
                }
            }
            if (dht_ && dht_v6_) {
                dht_->SetSiblingNode(dht_v6_.get());
                dht_v6_->SetSiblingNode(dht_.get());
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
            if (dht_) {
                dht_->SetSiblingNode(nullptr);
            }
            if (dht_v6_) {
                dht_v6_->SetSiblingNode(nullptr);
            }
            dht_.reset();
            dht_v6_.reset();
        }
    }

    if (need_lsd && !lsd_) {
        if (auto lsd_res = LsdService::Create(); lsd_res.has_value()) {
            lsd_ = std::move(*lsd_res);
            if (poller_.has_value()) {
                (void)poller_->Add(lsd_->NativeHandle(), PollEvents::Read);
                if (lsd_->NativeHandleV6() != kInvalidSocket) {
                    (void)poller_->Add(lsd_->NativeHandleV6(), PollEvents::Read);
                }
            }
        }
    } else if (!need_lsd && lsd_) {
        if (poller_.has_value()) {
            (void)poller_->Remove(lsd_->NativeHandle());
            if (lsd_->NativeHandleV6() != kInvalidSocket) {
                (void)poller_->Remove(lsd_->NativeHandleV6());
            }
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
        ts->SetBindConfig(bind_cfg_);
    }
    if (metadata_preview_) {
        metadata_preview_->SetUtpManager(utp_.get());
        metadata_preview_->SetWebSeedManager(web_seeds_.get());
        metadata_preview_->SetIpFilter(ip_filter_, &ip_filter_blocked_count_);
        metadata_preview_->SetBindConfig(bind_cfg_);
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
    search_.Stop();
    if (rss_) {
        rss_->RequestStop();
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
        if (lsd_->NativeHandleV6() != kInvalidSocket) {
            (void)poller_->Remove(lsd_->NativeHandleV6());
        }
    }
    if (port_mapper_) {
        port_mapper_.reset();
    }
    lsd_.reset();
    if (dht_) {
        dht_->SetSiblingNode(nullptr);
    }
    if (dht_v6_) {
        dht_v6_->SetSiblingNode(nullptr);
    }
    dht_.reset();
    dht_v6_.reset();
    utp_.reset();
    udp_socket_.reset();
    udp_socket_v6_.reset();
    listener_.reset();
    listener_v6_.reset();
    web_seeds_.reset();
    trackers_.reset();
    rss_.reset();
    cmd_runner_.reset();
    disk_.reset();
    poller_.reset();
}

void Session::SetSnapshotCallback(std::function<void()> callback) {
    std::scoped_lock lock(snapshot_mutex_);
    snapshot_callback_ = std::move(callback);
}

std::filesystem::path
Session::ResolveAutoTmmPath(std::string_view category, std::span<const CategoryConfig> categories,
                            const std::filesystem::path& default_download_dir) {
    if (!category.empty()) {
        for (const auto& cat : categories) {
            if (cat.name == category && !cat.save_path.empty()) {
                return cat.save_path;
            }
        }
    }
    return default_download_dir;
}

Result<TorrentId> Session::AddTorrentBytes(std::span<const std::byte> torrent_bytes,
                                           std::filesystem::path save_path,
                                           std::vector<FilePriority> priorities,
                                           std::string category, std::optional<bool> auto_tmm,
                                           bool start_paused,
                                           CompletionModeOverride completion_mode) {
    auto meta = ParseTorrentBytes(torrent_bytes);
    if (!meta) {
        return std::unexpected(meta.error());
    }
    const auto cur = CurrentSettings();
    const std::filesystem::path tmm_path =
        ResolveAutoTmmPath(category, cur.categories, cur.download_dir);
    if (save_path.empty()) {
        save_path = tmm_path;
    }
    const bool use_auto_tmm =
        auto_tmm.has_value() ? *auto_tmm : (cur.default_auto_tmm && save_path == tmm_path);
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddTorrent{.id = id,
                                 .meta = std::move(*meta),
                                 .save_path = std::move(save_path),
                                 .priorities = std::move(priorities),
                                 .category = std::move(category),
                                 .auto_tmm = use_auto_tmm,
                                 .start_paused = start_paused,
                                 .completion_mode = completion_mode});
    return id;
}

Result<TorrentId> Session::AddTorrentFile(const std::filesystem::path& torrent_path,
                                          std::filesystem::path save_path,
                                          std::vector<FilePriority> priorities,
                                          std::string category, std::optional<bool> auto_tmm,
                                          bool start_paused,
                                          CompletionModeOverride completion_mode) {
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
    return AddTorrentBytes(buf, std::move(save_path), std::move(priorities), std::move(category),
                           auto_tmm, start_paused, completion_mode);
}

Result<TorrentId> Session::AddTorrentMeta(TorrentMeta meta, std::filesystem::path save_path,
                                          std::vector<FilePriority> priorities,
                                          std::string category, std::optional<bool> auto_tmm,
                                          bool start_paused,
                                          CompletionModeOverride completion_mode) {
    const auto cur = CurrentSettings();
    const std::filesystem::path tmm_path =
        ResolveAutoTmmPath(category, cur.categories, cur.download_dir);
    if (save_path.empty()) {
        save_path = tmm_path;
    }
    const bool use_auto_tmm =
        auto_tmm.has_value() ? *auto_tmm : (cur.default_auto_tmm && save_path == tmm_path);
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddTorrent{.id = id,
                                 .meta = std::move(meta),
                                 .save_path = std::move(save_path),
                                 .priorities = std::move(priorities),
                                 .category = std::move(category),
                                 .auto_tmm = use_auto_tmm,
                                 .start_paused = start_paused,
                                 .completion_mode = completion_mode});
    return id;
}

void Session::AppendLog(LogLevel level, LogCategory category, std::string message) {
    log_.Append(level, category, std::move(message));
}

Result<TorrentId> Session::AddMagnet(std::string_view magnet_uri, std::filesystem::path save_path,
                                     std::string category, std::optional<bool> auto_tmm,
                                     bool start_paused, CompletionModeOverride completion_mode) {
    auto magnet = ParseMagnetUri(magnet_uri);
    if (!magnet) {
        return std::unexpected(magnet.error());
    }
    const auto cur = CurrentSettings();
    const std::filesystem::path tmm_path =
        ResolveAutoTmmPath(category, cur.categories, cur.download_dir);
    if (save_path.empty()) {
        save_path = tmm_path;
    }
    const bool use_auto_tmm =
        auto_tmm.has_value() ? *auto_tmm : (cur.default_auto_tmm && save_path == tmm_path);
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddMagnet{.id = id,
                                .magnet = std::move(*magnet),
                                .save_path = std::move(save_path),
                                .category = std::move(category),
                                .auto_tmm = use_auto_tmm,
                                .start_paused = start_paused,
                                .completion_mode = completion_mode});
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
void Session::SetTorrentAutoTmm(TorrentId id, bool enabled) {
    EnqueueCommand(CmdSetAutoTmm{id, enabled});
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

void Session::SetGlobalRateLimits(std::optional<std::uint64_t> download_bps,
                                  std::optional<std::uint64_t> upload_bps) {
    EnqueueCommand(CmdSetGlobalRateLimits{download_bps, upload_bps});
}

void Session::SetTorrentSeedingOverrides(TorrentId id, double ratio, std::int32_t time_minutes) {
    EnqueueCommand(CmdSetSeedingOverrides{id, ratio, time_minutes});
}

void Session::SetTorrentCompletionMode(TorrentId id, CompletionModeOverride mode) {
    EnqueueCommand(CmdSetCompletionMode{id, mode});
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
    ts.SetBindConfig(bind_cfg_);
    ts.SetCompletionCallback(
        [this](CompletionNotice notice) { OnTorrentCompleted(std::move(notice)); });
    ts.SetLogCallback([this](LogLevel level, LogCategory category, std::string message) {
        log_.Append(level, category, std::move(message));
    });
    ts.SetTrafficCallback([this](std::uint64_t dl, std::uint64_t ul, std::uint64_t wasted,
                                 std::uint64_t hf_bytes, std::uint64_t hf_count) {
        session_downloaded_bytes_ += dl;
        session_uploaded_bytes_ += ul;
        session_wasted_bytes_ += wasted;
        session_hashfail_bytes_ += hf_bytes;
        session_hashfail_count_ += hf_count;
        lifetime_stats_.all_time_downloaded_bytes += dl;
        lifetime_stats_.all_time_uploaded_bytes += ul;
        lifetime_stats_.all_time_wasted_bytes += wasted;
        lifetime_stats_.all_time_hashfail_bytes += hf_bytes;
        lifetime_stats_.all_time_hashfail_count += hf_count;
    });
    ts.SetExternalIpCallback([this](const IpAddress& reporter, const IpAddress& observed) {
        if (dht_) {
            dht_->ReportExternalIpVote(reporter, observed);
        }
        if (dht_v6_) {
            dht_v6_->ReportExternalIpVote(reporter, observed);
        }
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

void Session::ResetLifetimeStats() { EnqueueCommand(CmdResetLifetimeStats{}); }

void Session::AddRssFeed(std::string url, std::uint32_t refresh_minutes) {
    EnqueueCommand(CmdAddRssFeed{std::move(url), refresh_minutes});
}

void Session::RemoveRssFeed(std::string url) { EnqueueCommand(CmdRemoveRssFeed{std::move(url)}); }

void Session::RefreshRssFeed(std::string url) { EnqueueCommand(CmdRefreshRssFeed{std::move(url)}); }

void Session::RefreshAllRssFeeds() { EnqueueCommand(CmdRefreshRssFeed{}); }

void Session::UpsertRssRule(RssRule rule) { EnqueueCommand(CmdUpsertRssRule{std::move(rule)}); }

void Session::RemoveRssRule(std::string name) { EnqueueCommand(CmdRemoveRssRule{std::move(name)}); }

void Session::DownloadRssArticle(std::string feed_url, std::string guid) {
    EnqueueCommand(CmdDownloadRssArticle{std::move(feed_url), std::move(guid)});
}

void Session::SetRssArticleDownloaded(std::string feed_url, std::string guid, bool downloaded) {
    EnqueueCommand(CmdSetRssArticleDownloaded{std::move(feed_url), std::move(guid), downloaded});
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

void Session::UpsertSearchIndexer(TorznabIndexerConfig config) {
    search_.UpsertSearchIndexer(std::move(config));
}

void Session::RemoveSearchIndexer(std::string id) { search_.RemoveSearchIndexer(std::move(id)); }
void Session::TestSearchIndexer(std::string id) { search_.TestSearchIndexer(std::move(id)); }
void Session::ClearTorznabSearch() { search_.ClearTorznabSearch(); }

void Session::StartTorznabSearch(std::string query, std::string category,
                                 std::vector<std::string> indexer_ids) {
    search_.StartTorznabSearch(std::move(query), std::move(category), std::move(indexer_ids));
}

void Session::DownloadSearchResult(std::string id, std::string category, bool paused) {
    search_.DownloadSearchResult(std::move(id), std::move(category), paused);
}

void Session::PublishSnapshot() {
    auto next = std::make_shared<SessionSnapshot>();
    next->search = search_.Snapshot();
    next->listen_port = bound_listen_port_.load();
    next->dht_nodes_v4 = dht_ ? dht_->RoutingTableSize() : 0U;
    next->dht_nodes_v6 = dht_v6_ ? dht_v6_->RoutingTableSize() : 0U;
    next->dht_nodes = next->dht_nodes_v4 + next->dht_nodes_v6;
    next->proxy_active = settings_.proxy.enabled && !settings_.proxy.host.empty();
    next->bound_interface = settings_.bind_interface;
    next->kill_switch_active = kill_switch_active_;
    next->ip_filter_rules = ip_filter_ ? ip_filter_->RuleCount() : 0U;
    next->ip_filter_blocked_count = ip_filter_blocked_count_.load(std::memory_order_relaxed);
    next->banned_peer_count = settings_.banned_ips.size();
    next->alt_speed_active = scheduler_.IsAltSpeedActive();
    next->effective_download_limit_bps = global_dl_limiter_.LimitBytesPerSec();
    next->effective_upload_limit_bps = global_ul_limiter_.LimitBytesPerSec();
    if (disk_) {
        next->disk_stats = disk_->GetStats();
    }
    const auto now_tp = std::chrono::steady_clock::now();
    if (cached_disk_space_dir_ != settings_.download_dir ||
        last_disk_space_check_.time_since_epoch().count() == 0 ||
        now_tp - last_disk_space_check_ >= std::chrono::seconds(5)) {
        cached_disk_space_dir_ = settings_.download_dir;
        last_disk_space_check_ = now_tp;
        const auto info = QueryDiskSpace(settings_.download_dir);
        cached_download_dir_free_bytes_ =
            info ? std::optional<std::uint64_t>{info->available_bytes} : std::nullopt;
    }
    next->download_dir_free_bytes = cached_download_dir_free_bytes_;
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
        for (const auto& p : snap.peers) {
            if (p.transport == TransportKind::Utp) {
                ++next->global_stats.utp_peers;
            } else if (p.transport == TransportKind::Socks5Tcp ||
                       p.transport == TransportKind::HttpProxyTcp) {
                ++next->global_stats.socks5_peers;
            } else {
                ++next->global_stats.tcp_peers;
            }
            if (p.is_ipv6) {
                ++next->global_stats.ipv6_peers;
            } else {
                ++next->global_stats.ipv4_peers;
            }
        }
        next->torrents.push_back(std::move(snap));
    }
    next->global_stats.all_time_downloaded_bytes = lifetime_stats_.all_time_downloaded_bytes;
    next->global_stats.all_time_uploaded_bytes = lifetime_stats_.all_time_uploaded_bytes;
    next->global_stats.all_time_wasted_bytes = lifetime_stats_.all_time_wasted_bytes;
    next->global_stats.all_time_hashfail_bytes = lifetime_stats_.all_time_hashfail_bytes;
    next->global_stats.all_time_hashfail_count = lifetime_stats_.all_time_hashfail_count;
    next->global_stats.session_downloaded_bytes = session_downloaded_bytes_;
    next->global_stats.session_uploaded_bytes = session_uploaded_bytes_;
    next->global_stats.session_wasted_bytes = session_wasted_bytes_;
    next->global_stats.session_hashfail_bytes = session_hashfail_bytes_;
    next->global_stats.session_hashfail_count = session_hashfail_count_;
    next->global_stats.session_count = lifetime_stats_.session_count;

    next->rss.feeds.reserve(rss_feeds_.size());
    for (const auto& rt : rss_feeds_) {
        next->rss.feeds.push_back(RssFeedSnapshot{
            .url = rt.config.url,
            .name = rt.config.name,
            .refresh_minutes = rt.config.refresh_minutes,
            .enabled = rt.config.enabled,
            .updating = rt.updating,
            .status = rt.status,
            .error_seq = rt.error_seq,
            .articles = rt.articles,
        });
    }
    next->rss.rules = rss_rules_;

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
    auto last_rss_poll = last_snapshot - std::chrono::seconds(14);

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

        if (rss_) {
            bool rss_dirty = false;
            const auto rss_fetches = rss_->PopFetchResults();
            for (const auto& res : rss_fetches) {
                for (auto& feed : rss_feeds_) {
                    if (feed.config.url != res.feed_url) {
                        continue;
                    }
                    feed.updating = false;
                    if (!res.feed.has_value()) {
                        feed.status = "Error: " + res.feed.error().message;
                        log_.Append(LogLevel::Warning, LogCategory::Session,
                                    std::format("RSS fetch failed ({}): {}", res.feed_url,
                                                res.feed.error().message));
                    } else {
                        if (feed.config.name.empty() && !res.feed->title.empty()) {
                            feed.config.name = res.feed->title;
                        }
                        feed.articles = res.feed->articles;
                        feed.status = std::format("OK ({} items)", feed.articles.size());
                        EvaluateRssRulesForFeed(feed);
                        SaveRssState();
                    }
                    rss_dirty = true;
                    break;
                }
            }

            const auto rss_dls = rss_->PopDownloadResults();
            auto mark_rss_article_downloaded = [&](std::string_view feed_url,
                                                   std::string_view guid) {
                for (auto& feed : rss_feeds_) {
                    if (feed.config.url != feed_url) {
                        continue;
                    }
                    if (std::ranges::find(feed.config.seen_guids, guid) ==
                        feed.config.seen_guids.end()) {
                        feed.config.seen_guids.emplace_back(guid);
                        if (feed.config.seen_guids.size() > 500U) {
                            feed.config.seen_guids.erase(feed.config.seen_guids.begin());
                        }
                    }
                    for (auto& art : feed.articles) {
                        if (art.guid == guid) {
                            art.downloaded = true;
                            break;
                        }
                    }
                    SaveRssState();
                    rss_dirty = true;
                    break;
                }
            };
            auto revert_failed_rss_article = [&](std::string_view feed_url, std::string_view guid,
                                                 std::string_view reason) {
                for (auto& feed : rss_feeds_) {
                    if (feed.config.url != feed_url) {
                        continue;
                    }
                    feed.status = reason.empty() ? "Error: Download failed"
                                                 : std::format("Error: {}", reason);
                    ++feed.error_seq;
                    std::erase(feed.config.seen_guids, guid);
                    for (auto& art : feed.articles) {
                        if (art.guid == guid) {
                            art.downloaded = false;
                            break;
                        }
                    }
                    SaveRssState();
                    rss_dirty = true;
                    break;
                }
            };
            for (const auto& dl : rss_dls) {
                if (!dl.target) {
                    log_.Append(LogLevel::Warning, LogCategory::Session,
                                std::format("RSS torrent download failed ({}): {}", dl.guid,
                                            dl.target.error().message));
                    revert_failed_rss_article(dl.feed_url, dl.guid, dl.target.error().message);
                    continue;
                }
                if (const auto* magnet = std::get_if<std::string>(&*dl.target)) {
                    if (!ParseMagnetUri(*magnet)) {
                        log_.Append(
                            LogLevel::Warning, LogCategory::Session,
                            std::format("RSS item '{}' returned an invalid magnet", dl.guid));
                        revert_failed_rss_article(dl.feed_url, dl.guid, "Invalid magnet link");
                    } else {
                        const std::filesystem::path target_dir =
                            dl.save_path.empty()
                                ? ResolveAutoTmmPath(dl.category, settings_.categories,
                                                     settings_.download_dir)
                                : std::filesystem::path(dl.save_path);
                        const std::optional<bool> tmm_opt =
                            dl.save_path.empty() ? std::optional<bool>(settings_.default_auto_tmm)
                                                 : std::optional<bool>(false);
                        if (AddMagnet(*magnet, target_dir, dl.category, tmm_opt, dl.add_paused)
                                .has_value()) {
                            mark_rss_article_downloaded(dl.feed_url, dl.guid);
                        } else {
                            log_.Append(LogLevel::Warning, LogCategory::Session,
                                        std::format("RSS item '{}' failed to add magnet", dl.guid));
                            revert_failed_rss_article(dl.feed_url, dl.guid, "Failed to add magnet");
                        }
                    }
                    continue;
                }
                const auto& bytes = std::get<std::vector<std::byte>>(*dl.target);
                if (auto meta = ParseTorrentBytes(bytes); meta.has_value()) {
                    const std::filesystem::path target_dir =
                        dl.save_path.empty() ? ResolveAutoTmmPath(dl.category, settings_.categories,
                                                                  settings_.download_dir)
                                             : std::filesystem::path(dl.save_path);
                    const auto added = AddTorrentMeta(
                        std::move(*meta), target_dir, {}, dl.category,
                        dl.save_path.empty() ? std::optional<bool>(settings_.default_auto_tmm)
                                             : std::optional<bool>(false),
                        dl.add_paused);
                    if (added.has_value()) {
                        mark_rss_article_downloaded(dl.feed_url, dl.guid);
                    } else {
                        log_.Append(LogLevel::Warning, LogCategory::Session,
                                    std::format("RSS item '{}' failed to add torrent ({})",
                                                dl.guid, added.error().message));
                        revert_failed_rss_article(dl.feed_url, dl.guid, added.error().message);
                    }
                } else {
                    const std::string ct =
                        dl.content_type.empty() ? "unknown" : dl.content_type;
                    log_.Append(
                        LogLevel::Warning, LogCategory::Session,
                        std::format(
                            "RSS item '{}' is not a valid .torrent file ({}; url={}, content-type={}, bytes={})",
                            dl.guid, meta.error().message, dl.torrent_url, ct, bytes.size()));
                    revert_failed_rss_article(
                        dl.feed_url, dl.guid,
                        std::format("Not a valid .torrent ({})", meta.error().message));
                }
            }
            if (rss_dirty) {
                PublishSnapshot();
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
                if (lsd_ && (ev.handle == lsd_->NativeHandle() ||
                             (lsd_->NativeHandleV6() != kInvalidSocket &&
                              ev.handle == lsd_->NativeHandleV6()))) {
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
        for (auto& [id, ts] : torrents_) {
            ts->OnTick(now, lport, global_dl_limiter_, global_ul_limiter_, &half_open_budget);
            if (ts->ConsumeSeedLimitRemoveRequested()) {
                log_.Append(LogLevel::Info, LogCategory::Torrent,
                            std::format("Seeding limit reached: {}", ts->Name()));
                RemoveTorrent(id, false);
            }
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
            if (rss_ && now - last_rss_poll >= std::chrono::seconds(15)) {
                last_rss_poll = now;
                for (auto& feed : rss_feeds_) {
                    if (!feed.config.enabled || feed.updating) {
                        continue;
                    }
                    const auto interval = std::chrono::minutes(
                        std::max<std::uint32_t>(1U, feed.config.refresh_minutes));
                    if (feed.last_poll == std::chrono::steady_clock::time_point{} ||
                        now - feed.last_poll >= interval) {
                        feed.updating = true;
                        feed.status = "Updating...";
                        feed.last_poll = now;
                        rss_->RequestFeedFetch(feed.config.url);
                    }
                }
            }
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
            if (!settings_.bind_interface.empty()) {
                const auto res =
                    ResolveBoundInterface(settings_.bind_interface, EnumerateCurrentInterfaces());
                BindConfig probe;
                probe.restricted = true;
                bool probe_kill = true;
                if (res.available) {
                    probe.ipv4 = res.ipv4;
                    probe.ipv6 = res.ipv6;
                    probe_kill = false;
                }
                if (probe != bind_cfg_ || probe_kill != kill_switch_active_) {
                    ApplyNetworkSettings();
                    PublishSnapshot();
                }
            }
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
