#include "session/session.hpp"

#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>

#include "bencode/bencode.hpp"
#include "crypto/random.hpp"
#include "peer/peer_codec.hpp"
#include "peer/tcp_transport.hpp"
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

    if (settings_.enable_dht) {
        auto dht_res = DhtNode::Create(
            Endpoint{IpAddress::AnyV4(), bound_listen_port_.load()},
            [this](const InfoHash& hash, std::span<const Endpoint> peers) {
                if (auto* ts = FindTorrentByHash(hash); ts != nullptr && !ts->IsPrivate()) {
                    ts->AddCandidatePeers(peers);
                }
            }
        );
        if (dht_res.has_value()) {
            dht_ = std::move(*dht_res);
            (void)poller_->Add(dht_->NativeHandle(), PollEvents::Read);
            dht_->BootstrapDefaults();
        }
    }

    if (settings_.enable_lsd) {
        if (auto lsd_res = LsdService::Create(); lsd_res.has_value()) {
            lsd_ = std::move(*lsd_res);
            (void)poller_->Add(lsd_->NativeHandle(), PollEvents::Read);
        }
    }

    if (settings_.enable_port_mapping) {
        port_mapper_ = std::make_unique<PortMapper>();
        port_mapper_->MapPortAsync(bound_listen_port_.load());
    }

    LoadPersistedState();
    PublishSnapshot();
    reactor_thread_ = std::jthread([this](std::stop_token token) { ReactorLoop(token); });
    return {};
}

void Session::Stop() noexcept {
    if (!started_.exchange(false)) {
        return;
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
    if (listener_.has_value() && poller_.has_value()) {
        (void)poller_->Remove(listener_->NativeHandle());
    }
    if (dht_ && poller_.has_value()) {
        (void)poller_->Remove(dht_->NativeHandle());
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
    listener_.reset();
    trackers_.reset();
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
    std::vector<FilePriority> priorities
) {
    auto meta = ParseTorrentBytes(torrent_bytes);
    if (!meta) {
        return std::unexpected(meta.error());
    }
    if (save_path.empty()) {
        save_path = CurrentSettings().download_dir;
    }
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddTorrent{
        .id = id,
        .meta = std::move(*meta),
        .save_path = std::move(save_path),
        .priorities = std::move(priorities)
    });
    return id;
}

Result<TorrentId> Session::AddTorrentFile(
    const std::filesystem::path& torrent_path,
    std::filesystem::path save_path,
    std::vector<FilePriority> priorities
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
    return AddTorrentBytes(buf, std::move(save_path), std::move(priorities));
}

Result<TorrentId> Session::AddMagnet(std::string_view magnet_uri, std::filesystem::path save_path) {
    auto magnet = ParseMagnetUri(magnet_uri);
    if (!magnet) {
        return std::unexpected(magnet.error());
    }
    if (save_path.empty()) {
        save_path = CurrentSettings().download_dir;
    }
    const TorrentId id = next_torrent_id_.fetch_add(1U, std::memory_order_relaxed);
    EnqueueCommand(CmdAddMagnet{
        .id = id,
        .magnet = std::move(*magnet),
        .save_path = std::move(save_path)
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
    }
    return nullptr;
}

void Session::ProcessCommands() {
    std::vector<Command> batch;
    {
        std::scoped_lock lock(cmd_mutex_);
        batch.swap(commands_);
    }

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
            ts->InitializeWithMeta(std::move(c->meta), std::move(c->priorities));
            if (dht_ && !ts->IsPrivate()) {
                dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
            }
            torrents_.insert_or_assign(c->id, std::move(ts));
        } else if (auto* c = std::get_if<CmdAddMagnet>(&cmd)) {
            if (FindTorrentByHash(c->magnet.info_hash) != nullptr) {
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
        } else if (const auto* c = std::get_if<CmdPause>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Pause();
            }
        } else if (const auto* c = std::get_if<CmdResume>(&cmd)) {
            if (auto it = torrents_.find(c->id); it != torrents_.end()) {
                it->second->Resume();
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
        } else if (auto* c = std::get_if<CmdUpdateSettings>(&cmd)) {
            std::scoped_lock lock(settings_mutex_);
            settings_ = std::move(c->settings);
            global_dl_limiter_.SetLimitBytesPerSec(settings_.download_limit_bps);
            global_ul_limiter_.SetLimitBytesPerSec(settings_.upload_limit_bps);
        }
    }
}

void Session::AcceptInbound() {
    while (listener_.has_value()) {
        auto acc = listener_->Accept();
        if (!acc || !acc->has_value()) {
            break;
        }
        auto& [sock, remote_ep] = **acc;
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
        const auto rx = peer.RxBuffer();
        if (rx.empty()) {
            return;
        }

        if (!peer.mse_responder && rx[0] != std::byte{19}) {
            if (settings_.encryption == EncryptionPolicy::Disable) {
                (void)poller_->Remove(handle);
                peer.Close();
                pending_inbound_.erase(it);
                return;
            }
            std::vector<InfoHash> hashes;
            hashes.reserve(torrents_.size());
            for (const auto& [_, ts] : torrents_) {
                hashes.push_back(ts->Hash());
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
                (void)poller_->Remove(handle);
                peer.Close();
                pending_inbound_.erase(it);
                return;
            }
            peer.ConsumeRx(before - rx_tmp.size());
            if (!tx_out.empty()) {
                peer.QueueRawSend(tx_out);
                (void)peer.FlushSend();
            }
            if (*st != MseState::Established) {
                return;
            }
            if (peer.mse_responder->UseRc4()) {
                auto [tx_c, rx_c] = peer.mse_responder->TakeCiphers();
                peer.EnableEncryption(tx_c, rx_c);
            }
            const auto init_ia = peer.mse_responder->InitialPayload();
            if (!init_ia.empty()) {
                peer.PrependRx(init_ia);
            }
            peer.mse_responder.reset();
            peer.SetState(PeerState::Handshaking);
        } else if (settings_.encryption == EncryptionPolicy::Require) {
            (void)poller_->Remove(handle);
            peer.Close();
            pending_inbound_.erase(it);
            return;
        }

        PeerHandshake hs;
        auto ok = TryDecodeHandshake(peer.RxBuffer(), hs);
        if (!ok) {
            (void)poller_->Remove(handle);
            peer.Close();
            pending_inbound_.erase(it);
            return;
        }
        if (*ok) {
            auto* target = FindTorrentByHash(hs.info_hash);
            if (target == nullptr) {
                (void)poller_->Remove(handle);
                peer.Close();
                pending_inbound_.erase(it);
                return;
            }
            peer.ConsumeRx(kHandshakeSize);
            peer.SetPeerHandshake(hs);
            peer.SetState(PeerState::Active);

            PeerHandshake reply{};
            reply.SetSupportsExtensions(true);
            reply.SetSupportsDht(!target->IsPrivate() && settings_.enable_dht);
            reply.info_hash = hs.info_hash;
            reply.peer_id = local_peer_id_;
            peer.QueueRawSend(EncodeHandshake(reply));
            peer.MarkHandshakeSent();
            (void)peer.FlushSend();

            auto owned = std::move(it->second);
            pending_inbound_.erase(it);
            (void)poller_->Remove(handle);
            target->AttachInboundPeer(std::move(owned));
        }
    }
}

void Session::PublishSnapshot() {
    auto next = std::make_shared<SessionSnapshot>();
    next->listen_port = bound_listen_port_.load();
    next->dht_nodes = dht_ ? dht_->RoutingTableSize() : 0U;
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

        const auto ready = poller_->Poll(std::chrono::milliseconds(100));
        if (ready.has_value()) {
            const std::uint16_t lport = bound_listen_port_.load();
            for (const auto& ev : *ready) {
                if (listener_.has_value() && ev.handle == listener_->NativeHandle()) {
                    AcceptInbound();
                    continue;
                }
                if (dht_ && ev.handle == dht_->NativeHandle()) {
                    dht_->OnReadable();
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
        if (dht_) {
            dht_->OnTick(now);
        }
        if (lsd_ && now - last_lsd >= std::chrono::seconds(60)) {
            last_lsd = now;
            std::vector<InfoHash> pub_hashes;
            for (const auto& [_, ts] : torrents_) {
                if (!ts->IsPrivate() && ts->State() != TorrentState::Paused) {
                    pub_hashes.push_back(ts->Hash());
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
            const FilePriority prio = s.file_index < resume.file_priorities.size()
                ? resume.file_priorities[s.file_index]
                : FilePriority::Normal;
            if (prio == FilePriority::Skip) continue;
            const auto fpath = save_path / meta.files[s.file_index].relative_path;
            std::error_code ec;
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
                if (ValidateResumeAgainstDisk(*meta, *rdec, save_path)) {
                    resume = std::move(*rdec);
                }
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
        ts->InitializeWithMeta(std::move(*meta), std::move(prios), std::move(resume));
        if (dht_ && !ts->IsPrivate()) {
            dht_->StartGetPeersLookup(ts->Hash(), bound_listen_port_.load(), true);
        }
        torrents_.insert_or_assign(id, std::move(ts));
    }
}

} // namespace harbour
