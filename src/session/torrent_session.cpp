#include "session/torrent_session.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <ctime>
#include <ranges>

#include "crypto/merkle_tree.hpp"
#include "peer/socks5_transport.hpp"
#include "peer/tcp_transport.hpp"
#include "peer/utp_transport.hpp"

namespace harbour {

namespace {

constexpr std::size_t kRequestPipelineDepth = 16U;

} // namespace

TorrentSession::TorrentSession(
    TorrentId id,
    InfoHash info_hash,
    std::string display_name,
    std::filesystem::path save_path,
    std::vector<std::vector<std::string>> tracker_tiers,
    std::array<std::byte, 20> local_peer_id,
    const SessionSettings& settings,
    DiskManager& disk,
    TrackerManager& trackers,
    Poller& poller
)
    : id_(id),
      info_hash_(info_hash),
      info_hash_v1_(info_hash),
      display_name_(std::move(display_name)),
      save_path_(std::move(save_path)),
      tracker_tiers_(std::move(tracker_tiers)),
      local_peer_id_(local_peer_id),
      settings_(&settings),
      disk_(&disk),
      trackers_(&trackers),
      poller_(&poller),
      dl_limiter_(0),
      ul_limiter_(0) {
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            tracker_statuses_.push_back(TrackerSnapshot{url, "Pending", 0U, 0U});
        }
    }
    trackers_->RegisterTorrent(id_, tracker_tiers_);
}

void TorrentSession::InitializeWithMeta(
    TorrentMeta meta,
    std::vector<FilePriority> priorities,
    std::optional<ResumeData> resume
) {
    display_name_ = meta.name;
    if (!meta.tracker_tiers.empty() && tracker_tiers_.empty()) {
        tracker_tiers_ = meta.tracker_tiers;
        tracker_statuses_.clear();
        for (const auto& tier : tracker_tiers_) {
            for (const auto& url : tier) {
                tracker_statuses_.push_back(TrackerSnapshot{url, "Pending", 0U, 0U});
            }
        }
        trackers_->RegisterTorrent(id_, tracker_tiers_);
    }

    if (priorities.empty()) {
        priorities.assign(meta.files.size(), FilePriority::Normal);
    }
    file_priorities_ = std::move(priorities);

    std::vector<bool> initial_have(meta.PieceCount(), false);
    bool have_valid_resume = false;
    if (resume.has_value() && resume->have_pieces.size() == meta.PieceCount()) {
        initial_have = resume->have_pieces;
        uploaded_bytes_ = resume->uploaded_bytes;
        downloaded_bytes_ = resume->downloaded_bytes;
        sequential_ = resume->sequential;
        have_valid_resume = true;
    }

    if (resume.has_value()) {
        category_ = resume->category;
        tags_ = resume->tags;
        if (resume->queue_position > 0U) {
            queue_position_ = resume->queue_position;
        }
        seeding_seconds_ = resume->seeding_seconds;
        seed_ratio_override_ = resume->seed_ratio_override;
        seed_time_override_minutes_ = resume->seed_time_override_minutes;
        if (!resume->final_save_path.empty()) {
            final_save_path_ = resume->final_save_path;
        }
        uses_incomplete_ext_ = resume->uses_incomplete_ext;
        if (resume->download_limit_bps > 0ULL || resume->upload_limit_bps > 0ULL) {
            SetRateLimits(resume->download_limit_bps, resume->upload_limit_bps);
        }
        if (!resume->web_seeds.empty()) {
            SetWebSeeds(resume->web_seeds);
        }
    } else {
        uses_incomplete_ext_ = settings_->storage_staging.append_incomplete_ext;
        if (settings_->storage_staging.use_incomplete_dir &&
            !settings_->storage_staging.incomplete_dir.empty() &&
            save_path_ != settings_->storage_staging.incomplete_dir) {
            final_save_path_ = save_path_;
            save_path_ = settings_->storage_staging.incomplete_dir;
        }
    }

    meta_ = std::move(meta);
    info_hash_v1_ = meta_->info_hash_v1;
    info_hash_v2_ = meta_->info_hash_v2;
    metadata_fetcher_.reset();
    InitMissingPieceLayers();
    picker_ = std::make_unique<PiecePicker>(*meta_, initial_have, file_priorities_, sequential_);
    (void)disk_->RegisterTorrent(
        id_, *meta_, save_path_, file_priorities_, uses_incomplete_ext_
    );

    if (web_seeds_.empty() && !meta_->web_seeds.empty()) {
        SetWebSeeds(meta_->web_seeds);
    }

    if (resume.has_value() && resume->paused) {
        user_paused_ = true;
        state_ = TorrentState::Paused;
    } else if (have_valid_resume) {
        user_paused_ = false;
        state_ = picker_->IsComplete() ? TorrentState::Seeding : TorrentState::Downloading;
        announced_completed_ = picker_->IsComplete();
    } else {
        state_ = TorrentState::Checking;
        disk_->AsyncCheckExistingData(id_);
    }

    for (auto& [_, p] : peers_) {
        if (p->State() == PeerState::Active) {
            p->InitBitfield(meta_->PieceCount());
            if (p->deferred_bitfield.has_value() &&
                ValidateBitfield(*p->deferred_bitfield, meta_->PieceCount())) {
                p->SetBitfield(*p->deferred_bitfield);
                p->deferred_bitfield.reset();
            }
            for (std::uint32_t hp : p->deferred_haves) {
                if (hp < meta_->PieceCount()) {
                    p->SetPeerHasPiece(hp);
                }
            }
            p->deferred_haves.clear();
            if (picker_ && p->PeerHaveCount() > 0U) {
                picker_->AddPeerBitfield(p->PeerPieces());
            }
            if (p->RemoteHandshake().SupportsExtensions()) {
                SendExtendedHandshake(*p, 0U);
            }
            if (p->peer_supports_v2) {
                RequestMissingPieceLayers(*p);
            }
            UpdateInterest(*p);
            FillPipeline(*p);
        }
    }
}

std::optional<InfoHash> TorrentSession::SecondarySwarmHash() const noexcept {
    if (info_hash_v1_.has_value() && info_hash_v2_.has_value()) {
        return TruncateV2InfoHash(*info_hash_v2_);
    }
    return std::nullopt;
}

void TorrentSession::InitMissingPieceLayers() {
    pending_layer_reqs_.clear();
    if (!meta_.has_value() || !meta_->HasV2() || meta_->piece_length == 0U) {
        return;
    }
    for (const auto& f : meta_->files) {
        if (f.is_pad || f.length <= meta_->piece_length || !f.pieces_root.has_value()) {
            continue;
        }
        if (meta_->piece_layers.contains(*f.pieces_root)) {
            continue;
        }
        const auto fpieces = static_cast<std::uint32_t>(
            (f.length + meta_->piece_length - 1ULL) / meta_->piece_length
        );
        pending_layer_reqs_.push_back(PendingPieceLayerReq{
            .pieces_root = *f.pieces_root,
            .piece_count = fpieces,
            .next_index = 0,
            .collected = {},
            .in_flight = false,
            .peer_id = 0,
            .sent_at = {}
        });
    }
}

void TorrentSession::RequestMissingPieceLayers(PeerConnection& peer) {
    if (!meta_.has_value() || !meta_->HasV2() || !peer.peer_supports_v2 ||
        peer.State() != PeerState::Active) {
        return;
    }
    const std::uint32_t base_layer = PieceLayerHeight(meta_->piece_length);
    const auto now = std::chrono::steady_clock::now();
    for (auto& req : pending_layer_reqs_) {
        if (req.in_flight || req.next_index >= req.piece_count) {
            continue;
        }
        const std::uint32_t remaining = req.piece_count - req.next_index;
        const std::uint32_t chunk = std::min<std::uint32_t>(512U, NextPow2U32(remaining));
        std::uint32_t proof_layers = 0U;
        if (req.piece_count > chunk) {
            const std::uint32_t total_h = MerkleTreeHeight(req.piece_count);
            const std::uint32_t chunk_h = static_cast<std::uint32_t>(std::countr_zero(chunk));
            if (total_h > chunk_h) {
                proof_layers = total_h - chunk_h;
            }
        }
        peer.QueueMessage(WireHashRequest{
            req.pieces_root,
            base_layer,
            req.next_index,
            chunk,
            proof_layers
        });
        req.in_flight = true;
        req.peer_id = peer.Id();
        req.sent_at = now;
        break;
    }
}

void TorrentSession::Pause() {
    user_paused_ = true;
    if (state_ == TorrentState::Paused) {
        return;
    }
    state_ = TorrentState::Paused;
    ShutdownAllPeers();
    disk_->AsyncFlushTorrent(id_);
}

void TorrentSession::Resume() {
    user_paused_ = false;
    if (state_ != TorrentState::Paused && state_ != TorrentState::Queued) {
        return;
    }
    if (!meta_.has_value()) {
        state_ = TorrentState::FetchingMetadata;
    } else if (picker_ && picker_->IsComplete()) {
        state_ = TorrentState::Seeding;
    } else {
        state_ = TorrentState::Downloading;
    }
    next_announce_ = std::chrono::steady_clock::now();
}

void TorrentSession::SetQueued(bool queued) {
    if (user_paused_ || state_ == TorrentState::Checking || state_ == TorrentState::Error) {
        return;
    }
    if (queued) {
        if (state_ == TorrentState::Queued) {
            return;
        }
        state_ = TorrentState::Queued;
        ShutdownAllPeers();
        disk_->AsyncFlushTorrent(id_);
    } else if (state_ == TorrentState::Queued) {
        if (!meta_.has_value()) {
            state_ = TorrentState::FetchingMetadata;
        } else if (picker_ && picker_->IsComplete()) {
            state_ = TorrentState::Seeding;
        } else {
            state_ = TorrentState::Downloading;
        }
        next_announce_ = std::chrono::steady_clock::now();
    }
}

void TorrentSession::AddTag(const std::string& tag) {
    if (tag.empty()) {
        return;
    }
    if (std::ranges::find(tags_, tag) == tags_.end()) {
        tags_.push_back(tag);
    }
}

void TorrentSession::RemoveTag(const std::string& tag) {
    std::erase(tags_, tag);
}

void TorrentSession::SetRateLimits(std::uint64_t download_bps, std::uint64_t upload_bps) noexcept {
    dl_limiter_.SetLimitBytesPerSec(download_bps);
    ul_limiter_.SetLimitBytesPerSec(upload_bps);
}

void TorrentSession::SetSeedingOverrides(double ratio, std::int32_t time_minutes) noexcept {
    seed_ratio_override_ = ratio < 0.0 ? -1.0 : ratio;
    seed_time_override_minutes_ = time_minutes < 0 ? -1 : time_minutes;
}

void TorrentSession::SetTrackers(std::vector<std::vector<std::string>> tiers) {
    tracker_tiers_ = std::move(tiers);
    tracker_statuses_.clear();
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            tracker_statuses_.push_back(TrackerSnapshot{url, "Pending", 0U, 0U});
        }
    }
    trackers_->RegisterTorrent(id_, tracker_tiers_);
    next_announce_ = std::chrono::steady_clock::now();
}

void TorrentSession::SetWebSeeds(std::vector<std::string> urls) {
    if (picker_) {
        for (const auto& ws : web_seeds_) {
            if (ws.in_flight) {
                picker_->CancelPieceRequests(ws.active_piece, ws.virtual_peer_id);
            }
        }
    }
    web_seeds_.clear();
    std::uint64_t idx = 0U;
    for (auto& u : urls) {
        if (!u.starts_with("http://") && !u.starts_with("https://")) {
            continue;
        }
        const bool dup = std::ranges::any_of(web_seeds_, [&](const WebSeedEntry& e) {
            return e.url == u;
        });
        if (dup) {
            continue;
        }
        web_seeds_.push_back(WebSeedEntry{
            .url = std::move(u),
            .virtual_peer_id = 0x8000000000000000ULL + idx++
        });
    }
}

void TorrentSession::AddManualPeer(const Endpoint& ep) {
    if (ep.port == 0U) {
        return;
    }
    if (ip_filter_ && ip_filter_->IsBlocked(ep.ip)) {
        if (blocked_counter_ != nullptr) {
            blocked_counter_->fetch_add(1U, std::memory_order_relaxed);
        }
        return;
    }
    known_candidates_.insert(ep);
    candidate_peers_.push_front(ep);
    StartOutgoingConnections();
}

void TorrentSession::DisconnectPeersByIp(const IpAddress& ip) {
    std::vector<std::uint64_t> to_remove;
    for (const auto& [pid, peer] : peers_) {
        if (peer->RemoteEndpoint().ip == ip) {
            to_remove.push_back(pid);
        }
    }
    for (std::uint64_t pid : to_remove) {
        RemovePeer(pid);
    }
}

std::size_t TorrentSession::AllowedDownloadBytes(std::size_t desired) noexcept {
    std::size_t budget = dl_limiter_.TryConsume(desired);
    if (global_dl_limiter_ != nullptr) {
        budget = std::min(budget, global_dl_limiter_->TryConsume(budget));
    }
    return budget;
}

std::size_t TorrentSession::AllowedUploadBytes(std::size_t desired) noexcept {
    std::size_t budget = ul_limiter_.TryConsume(desired);
    if (global_ul_limiter_ != nullptr) {
        budget = std::min(budget, global_ul_limiter_->TryConsume(budget));
    }
    return budget;
}

void TorrentSession::SetFilePriorities(std::vector<FilePriority> priorities) {
    if (!meta_.has_value()) {
        return;
    }
    file_priorities_ = std::move(priorities);
    file_priorities_.resize(meta_->files.size(), FilePriority::Normal);
    disk_->UpdatePriorities(id_, file_priorities_);
    if (picker_) {
        picker_->SetFilePriorities(file_priorities_);
        if (state_ == TorrentState::Seeding && !picker_->IsComplete()) {
            state_ = TorrentState::Downloading;
            announced_completed_ = false;
        } else if (state_ == TorrentState::Downloading && picker_->IsComplete()) {
            state_ = TorrentState::Seeding;
        }
    }
}

void TorrentSession::SetSequential(bool sequential) {
    sequential_ = sequential;
    if (picker_) {
        picker_->SetSequential(sequential);
    }
}

void TorrentSession::ForceRecheck() {
    if (!meta_.has_value() || state_ == TorrentState::Checking) {
        return;
    }
    resume_after_check_ = (state_ != TorrentState::Paused);
    ShutdownAllPeers();
    error_message_.clear();
    state_ = TorrentState::Checking;
    disk_->AsyncCheckExistingData(id_);
}

void TorrentSession::ForceReannounce(std::uint16_t listen_port) {
    if (state_ == TorrentState::Paused || state_ == TorrentState::Checking) {
        return;
    }
    next_announce_ = std::chrono::steady_clock::now();
    RequestTrackerAnnounce(TrackerEvent::None, listen_port);
}

void TorrentSession::MoveStorage(std::filesystem::path new_save_path) {
    if (new_save_path.empty() || state_ == TorrentState::Checking) {
        return;
    }
    std::error_code eq_ec;
    if (new_save_path == save_path_ ||
        (std::filesystem::exists(save_path_, eq_ec) &&
         std::filesystem::exists(new_save_path, eq_ec) &&
         std::filesystem::equivalent(save_path_, new_save_path, eq_ec))) {
        return;
    }
    if (!meta_.has_value()) {
        save_path_ = std::move(new_save_path);
        return;
    }
    resume_after_move_ = (state_ != TorrentState::Paused);
    ShutdownAllPeers();
    error_message_.clear();
    state_ = TorrentState::Checking;
    disk_->AsyncMoveTorrent(id_, std::move(new_save_path));
}

void TorrentSession::DeletePayloadFiles() const {
    if (!meta_.has_value()) {
        return;
    }
    std::error_code ec;
    for (const auto& f : meta_->files) {
        const std::filesystem::path p = save_path_ / f.relative_path;
        std::filesystem::remove(p, ec);
        std::filesystem::path cur = p.parent_path();
        while (cur != save_path_ && cur.string().size() > save_path_.string().size()) {
            if (!std::filesystem::is_empty(cur, ec) || ec) {
                break;
            }
            std::filesystem::remove(cur, ec);
            cur = cur.parent_path();
        }
    }
    const std::filesystem::path parts_file =
        save_path_ / ".harbour_parts" / (meta_->InfoHashHex() + ".parts");
    std::filesystem::remove(parts_file, ec);
    const std::filesystem::path parts_dir = save_path_ / ".harbour_parts";
    if (std::filesystem::is_empty(parts_dir, ec) && !ec) {
        std::filesystem::remove(parts_dir, ec);
    }
}

void TorrentSession::AddCandidatePeers(std::span<const Endpoint> peers) {
    for (const auto& ep : peers) {
        if (ep.port == 0U) {
            continue;
        }
        if (ip_filter_ && ip_filter_->IsBlocked(ep.ip)) {
            if (blocked_counter_ != nullptr) {
                blocked_counter_->fetch_add(1U, std::memory_order_relaxed);
            }
            continue;
        }
        if (known_candidates_.insert(ep).second) {
            candidate_peers_.push_back(ep);
        }
    }
}

void TorrentSession::AttachInboundPeer(std::unique_ptr<PeerConnection> peer) {
    if (state_ == TorrentState::Paused || state_ == TorrentState::Queued ||
        peers_.size() >= settings_->max_connections_per_torrent) {
        peer->Close();
        return;
    }
    const std::uint64_t pid = next_peer_id_++;
    peer->SetId(pid);
    const NativeSocketHandle h = peer->NativeHandle();
    if (meta_.has_value()) {
        peer->InitBitfield(meta_->PieceCount());
    }
    if (h != kInvalidSocket) {
        (void)poller_->Add(h, peer->DesiredPollEvents());
        handle_to_peer_.insert_or_assign(h, pid);
    }
    auto* ptr = peer.get();
    peers_.insert_or_assign(pid, std::move(peer));
    if (meta_.has_value()) {
        SendBitfield(*ptr);
    }
    if (ptr->RemoteHandshake().SupportsExtensions()) {
        SendExtendedHandshake(*ptr, 0U);
    }
    if (!ptr->RxBuffer().empty()) {
        ProcessPeerRx(*ptr);
    }
    if (ptr->HasPendingWrite()) {
        (void)ptr->FlushSend();
        if (h != kInvalidSocket) {
            (void)poller_->Update(h, ptr->DesiredPollEvents());
        }
    }
}

bool TorrentSession::OwnsSocket(NativeSocketHandle handle) const noexcept {
    return handle_to_peer_.contains(handle);
}

void TorrentSession::StartOutgoingConnections() {
    if (state_ == TorrentState::Paused || state_ == TorrentState::Queued ||
        state_ == TorrentState::Checking || state_ == TorrentState::Error) {
        return;
    }
    while (!candidate_peers_.empty() && peers_.size() < settings_->max_connections_per_torrent) {
        const Endpoint ep = candidate_peers_.front();
        candidate_peers_.pop_front();

        if (ip_filter_ && ip_filter_->IsBlocked(ep.ip)) {
            if (blocked_counter_ != nullptr) {
                blocked_counter_->fetch_add(1U, std::memory_order_relaxed);
            }
            continue;
        }

        bool already_connected = false;
        for (const auto& [_, p] : peers_) {
            if (p->RemoteEndpoint() == ep) {
                already_connected = true;
                break;
            }
        }
        if (already_connected) {
            continue;
        }

        std::unique_ptr<PeerWireTransport> transport;
        if (settings_->proxy.enabled) {
            auto socks = Socks5Transport::ConnectNonBlocking(settings_->proxy, ep);
            if (!socks) {
                continue;
            }
            transport = std::make_unique<Socks5Transport>(std::move(*socks));
        } else {
            const bool can_utp = utp_manager_ != nullptr &&
                (settings_->transport_mode == TransportMode::UtpOnly ||
                 (settings_->transport_mode == TransportMode::PreferUtp &&
                  !utp_failed_endpoints_.contains(ep)));
            if (can_utp) {
                const UtpStreamId sid = utp_manager_->Connect(ep);
                transport = std::make_unique<UtpTransport>(*utp_manager_, sid, ep);
            } else if (settings_->transport_mode != TransportMode::UtpOnly) {
                auto tcp = TcpTransport::ConnectNonBlocking(ep);
                if (!tcp) {
                    continue;
                }
                transport = std::make_unique<TcpTransport>(std::move(*tcp));
            } else {
                continue;
            }
        }

        const std::uint64_t pid = next_peer_id_++;
        auto peer = std::make_unique<PeerConnection>(pid, std::move(transport), false);
        if (meta_.has_value()) {
            peer->InitBitfield(meta_->PieceCount());
        }
        const NativeSocketHandle h = peer->NativeHandle();
        if (h != kInvalidSocket) {
            (void)poller_->Add(h, peer->DesiredPollEvents());
            handle_to_peer_.insert_or_assign(h, pid);
        }
        peers_.insert_or_assign(pid, std::move(peer));
    }
}

void TorrentSession::InitiateOutboundHandshake(PeerConnection& peer, std::uint16_t listen_port) {
    if (settings_->encryption == EncryptionPolicy::Disable ||
        (settings_->encryption == EncryptionPolicy::Prefer &&
         mse_failed_endpoints_.contains(peer.RemoteEndpoint()))) {
        SendHandshake(peer, listen_port);
        (void)peer.FlushSend();
    } else {
        PeerHandshake hs{};
        hs.SetSupportsExtensions(true);
        hs.SetSupportsDht(!IsPrivate() && settings_->enable_dht);
        hs.SetSupportsV2(HasV2());
        hs.info_hash = info_hash_;
        hs.peer_id = local_peer_id_;
        const auto raw_hs = EncodeHandshake(hs);
        peer.mse_initiator = std::make_unique<MseInitiator>(info_hash_, raw_hs);
        peer.SetState(PeerState::MseHandshaking);
        peer.QueueRawSend(peer.mse_initiator->Start());
        peer.MarkHandshakeSent();
        (void)peer.FlushSend();
    }
}

void TorrentSession::PumpVirtualTransports(
    std::chrono::steady_clock::time_point /*now*/,
    std::uint16_t listen_port
) {
    std::vector<std::uint64_t> virtual_ids;
    for (const auto& [pid, p] : peers_) {
        if (p->NativeHandle() == kInvalidSocket) {
            virtual_ids.push_back(pid);
        }
    }

    for (std::uint64_t pid : virtual_ids) {
        const auto pit = peers_.find(pid);
        if (pit == peers_.end()) {
            continue;
        }
        PeerConnection& peer = *pit->second;
        if (peer.State() == PeerState::Connecting) {
            auto flushed = peer.FlushSend();
            if (!flushed) {
                const Endpoint ep = peer.RemoteEndpoint();
                const bool should_fallback = !peer.IsIncoming() &&
                    !settings_->proxy.enabled &&
                    settings_->transport_mode == TransportMode::PreferUtp &&
                    peer.Transport() == TransportKind::Utp &&
                    utp_failed_endpoints_.insert(ep).second;
                RemovePeer(pid);
                if (should_fallback) {
                    candidate_peers_.push_front(ep);
                }
                continue;
            }
            if (peer.State() == PeerState::Handshaking) {
                InitiateOutboundHandshake(peer, listen_port);
            }
            continue;
        }

        const std::size_t dl_budget = AllowedDownloadBytes(65536U);
        if (dl_budget > 0U) {
            auto rec = peer.PumpRecv(dl_budget);
            if (!rec) {
                RemovePeer(pid);
                continue;
            }
            if (rec.value() > 0U || !peer.RxBuffer().empty()) {
                ProcessPeerRx(peer);
                if (!peers_.contains(pid)) {
                    continue;
                }
            }
        }
        if (peer.State() == PeerState::Closing) {
            RemovePeer(pid);
            continue;
        }
        if (peer.HasPendingWrite()) {
            const std::size_t ul_budget = AllowedUploadBytes(65536U);
            if (ul_budget > 0U && !peer.FlushSend(ul_budget)) {
                RemovePeer(pid);
                continue;
            }
        }
    }
}

void TorrentSession::SendHandshake(PeerConnection& peer, std::uint16_t /*listen_port*/) {
    if (peer.HandshakeSent()) {
        return;
    }
    PeerHandshake hs{};
    hs.SetSupportsExtensions(true);
    hs.SetSupportsDht(!IsPrivate() && settings_->enable_dht);
    hs.SetSupportsV2(HasV2());
    hs.info_hash = info_hash_;
    hs.peer_id = local_peer_id_;
    const auto raw = EncodeHandshake(hs);
    peer.QueueRawSend(raw);
    peer.MarkHandshakeSent();
}

void TorrentSession::SendExtendedHandshake(PeerConnection& peer, std::uint16_t listen_port) {
    const std::uint32_t meta_size = meta_.has_value()
        ? static_cast<std::uint32_t>(meta_->raw_info_bytes.size())
        : 0U;
    auto payload = EncodeExtendedHandshake(
        listen_port,
        meta_size,
        IsPrivate(),
        settings_->enable_pex
    );
    peer.QueueMessage(WireExtended{0U, std::move(payload)});
}

void TorrentSession::SendBitfield(PeerConnection& peer) {
    if (!picker_) {
        return;
    }
    const auto& have = picker_->HavePieces();
    if (std::ranges::none_of(have, [](bool b) { return b; })) {
        return;
    }
    const std::size_t byte_len = (have.size() + 7U) / 8U;
    std::vector<std::byte> bf(byte_len, std::byte{0});
    for (std::size_t i = 0; i < have.size(); ++i) {
        if (have[i]) {
            bf[i / 8U] |= static_cast<std::byte>(1U << (7U - (i % 8U)));
        }
    }
    peer.QueueMessage(WireBitfield{std::move(bf)});
}

void TorrentSession::OnSocketReady(
    NativeSocketHandle handle,
    PollEvents events,
    std::uint16_t listen_port
) {
    const auto hit = handle_to_peer_.find(handle);
    if (hit == handle_to_peer_.end()) {
        return;
    }
    const std::uint64_t pid = hit->second;
    const auto pit = peers_.find(pid);
    if (pit == peers_.end()) {
        return;
    }
    PeerConnection& peer = *pit->second;

    if (HasEvent(events, PollEvents::Error) ||
        (HasEvent(events, PollEvents::HangUp) && !HasEvent(events, PollEvents::Read))) {
        RemovePeer(pid);
        return;
    }

    if (HasEvent(events, PollEvents::Write) || peer.State() == PeerState::Connecting) {
        const auto prev_state = peer.State();
        const std::size_t ul_budget =
            peer.State() == PeerState::Connecting ? 65536U : AllowedUploadBytes(65536U);
        if (ul_budget > 0U) {
            auto flushed = peer.FlushSend(ul_budget);
            if (!flushed) {
                RemovePeer(pid);
                return;
            }
            if (prev_state == PeerState::Connecting && peer.State() == PeerState::Handshaking) {
                InitiateOutboundHandshake(peer, listen_port);
            }
        }
    }

    if (HasEvent(events, PollEvents::Read) && peer.State() != PeerState::Connecting) {
        const std::size_t dl_budget = AllowedDownloadBytes(65536U);
        if (dl_budget > 0U) {
            auto rec = peer.PumpRecv(dl_budget);
            if (!rec) {
                RemovePeer(pid);
                return;
            }
            ProcessPeerRx(peer);
            if (peer.State() == PeerState::Closing) {
                RemovePeer(pid);
                return;
            }
        }
    }

    if (peer.HasPendingWrite()) {
        const std::size_t ul_budget = AllowedUploadBytes(65536U);
        if (ul_budget > 0U) {
            if (auto flushed = peer.FlushSend(ul_budget); !flushed) {
                RemovePeer(pid);
                return;
            }
        }
    }

    if (peers_.contains(pid)) {
        PollEvents desired = peer.DesiredPollEvents();
        if ((dl_limiter_.LimitBytesPerSec() > 0ULL && dl_limiter_.TryConsume(0U) == 0U) ||
            (global_dl_limiter_ != nullptr && global_dl_limiter_->LimitBytesPerSec() > 0ULL &&
             global_dl_limiter_->TryConsume(0U) == 0U)) {
            desired = static_cast<PollEvents>(
                static_cast<std::uint8_t>(desired) & ~static_cast<std::uint8_t>(PollEvents::Read)
            );
        }
        (void)poller_->Update(handle, desired);
    }
}

void TorrentSession::ProcessPeerRx(PeerConnection& peer) {
    if (peer.State() == PeerState::MseHandshaking && peer.mse_initiator) {
        std::vector<std::byte> rx_tmp(peer.RxBuffer().begin(), peer.RxBuffer().end());
        std::vector<std::byte> tx_out;
        const std::size_t before = rx_tmp.size();
        auto st = peer.mse_initiator->Advance(rx_tmp, tx_out);
        if (!st) {
            peer.Close();
            return;
        }
        peer.ConsumeRx(before - rx_tmp.size());
        if (!tx_out.empty()) {
            peer.QueueRawSend(tx_out);
        }
        if (*st == MseState::Established) {
            if (peer.mse_initiator->UseRc4()) {
                auto [tx_c, rx_c] = peer.mse_initiator->TakeCiphers();
                if (!rx_tmp.empty()) {
                    peer.ConsumeRx(rx_tmp.size());
                    rx_c.ApplyInPlace(rx_tmp);
                    peer.PrependRx(rx_tmp);
                }
                peer.EnableEncryption(tx_c, rx_c);
            }
            peer.mse_initiator.reset();
            peer.SetState(PeerState::Handshaking);
        } else {
            return;
        }
    }

    if (peer.State() == PeerState::Handshaking) {
        PeerHandshake remote_hs;
        auto ok = TryDecodeHandshake(peer.RxBuffer(), remote_hs);
        if (!ok) {
            peer.Close();
            return;
        }
        if (!*ok) {
            return;
        }
        const auto sec_hash = SecondarySwarmHash();
        const bool hash_ok = (remote_hs.info_hash == info_hash_) ||
                             (sec_hash.has_value() && remote_hs.info_hash == *sec_hash);
        if (!hash_ok || remote_hs.peer_id == local_peer_id_) {
            peer.Close();
            return;
        }
        peer.ConsumeRx(kHandshakeSize);
        peer.SetPeerHandshake(remote_hs);
        peer.peer_supports_v2 = remote_hs.SupportsV2();
        peer.negotiated_info_hash = remote_hs.info_hash;
        peer.SetState(PeerState::Active);
        if (remote_hs.SupportsExtensions()) {
            SendExtendedHandshake(peer, 0U);
        }
        if (meta_.has_value()) {
            SendBitfield(peer);
            if (peer.peer_supports_v2) {
                RequestMissingPieceLayers(peer);
            }
        }
    }

    while (peer.State() == PeerState::Active) {
        std::size_t consumed = 0;
        auto msg = TryDecodeWireMessage(peer.RxBuffer(), consumed);
        if (!msg) {
            peer.Close();
            return;
        }
        if (!msg->has_value()) {
            break;
        }
        peer.ConsumeRx(consumed);
        HandleWireMessage(peer, **msg);
    }
}

void TorrentSession::HandleWireMessage(PeerConnection& peer, WireMessage& msg) {
    if (std::holds_alternative<WireKeepAlive>(msg)) {
        return;
    }
    if (std::holds_alternative<WireChoke>(msg)) {
        peer.peer_choking = true;
        if (picker_) {
            picker_->CancelPeerRequests(peer.Id());
        }
        peer.outbound_requests.clear();
        return;
    }
    if (std::holds_alternative<WireUnchoke>(msg)) {
        peer.peer_choking = false;
        FillPipeline(peer);
        return;
    }
    if (std::holds_alternative<WireInterested>(msg)) {
        peer.peer_interested = true;
        if (peer.am_choking) {
            std::size_t unchoked = 0;
            for (const auto& [_, p] : peers_) {
                if (!p->am_choking) {
                    ++unchoked;
                }
            }
            if (unchoked < 4U) {
                next_choke_ = std::chrono::steady_clock::now();
            }
        }
        return;
    }
    if (std::holds_alternative<WireNotInterested>(msg)) {
        peer.peer_interested = false;
        return;
    }
    if (const auto* m = std::get_if<WireHave>(&msg)) {
        if (!meta_.has_value()) {
            peer.deferred_haves.push_back(m->piece_index);
            return;
        }
        if (m->piece_index >= meta_->PieceCount()) {
            return;
        }
        if (!peer.PeerHasPiece(m->piece_index)) {
            peer.SetPeerHasPiece(m->piece_index);
            if (picker_) {
                picker_->OnPeerHave(m->piece_index);
            }
        }
        UpdateInterest(peer);
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireBitfield>(&msg)) {
        if (!meta_.has_value()) {
            peer.deferred_bitfield = m->bitfield;
            return;
        }
        if (!ValidateBitfield(m->bitfield, meta_->PieceCount())) {
            peer.Close();
            return;
        }
        if (picker_ && peer.PeerHaveCount() > 0U) {
            picker_->OnPeerRemoved(peer.PeerPieces());
        }
        peer.SetBitfield(m->bitfield);
        if (picker_) {
            picker_->AddPeerBitfield(peer.PeerPieces());
        }
        UpdateInterest(peer);
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireRequest>(&msg)) {
        if (peer.am_choking || !picker_ || !meta_.has_value()) {
            return;
        }
        if (m->index >= meta_->PieceCount() || m->length == 0U || m->length > kBlockSize ||
            m->begin + m->length > meta_->PieceSize(m->index)) {
            return;
        }
        if (!picker_->HavePieces()[m->index]) {
            return;
        }
        disk_->AsyncReadBlock(id_, m->index, m->begin, m->length, peer.Id());
        return;
    }
    if (auto* m = std::get_if<WirePiece>(&msg)) {
        if (!picker_ || !meta_.has_value()) {
            return;
        }
        const std::size_t block_len = m->block.size();
        peer.RecordDownloadBytes(block_len);
        downloaded_bytes_ += block_len;
        peer.last_piece_time = std::chrono::steady_clock::now();
        peer.snubbed = false;

        std::erase_if(peer.outbound_requests, [&](const BlockId& b) {
            return b.piece == m->index && b.offset == m->begin;
        });

        const auto cancels = picker_->TakeEndgameCancellations(m->index, m->begin, peer.Id());
        for (const auto& [other_id, blk] : cancels) {
            if (auto it = peers_.find(other_id); it != peers_.end()) {
                it->second->QueueMessage(WireCancel{blk.piece, blk.offset, blk.length});
                std::erase_if(it->second->outbound_requests, [&](const BlockId& x) {
                    return x == blk;
                });
            }
        }

        disk_->AsyncWriteBlock(id_, m->index, m->begin, std::move(m->block));
        if (picker_->MarkBlockReceived(m->index, m->begin)) {
            disk_->AsyncVerifyPiece(id_, m->index);
        }
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireCancel>(&msg)) {
        std::erase_if(peer.incoming_requests, [&](const BlockId& b) {
            return b.piece == m->index && b.offset == m->begin && b.length == m->length;
        });
        return;
    }
    if (const auto* m = std::get_if<WireExtended>(&msg)) {
        if (m->ext_id == 0U) {
            auto ehs = ParseExtendedHandshake(m->payload);
            if (!ehs) return;
            peer.peer_ut_metadata_id = ehs->ut_metadata_id;
            peer.peer_ut_pex_id = ehs->ut_pex_id;
            peer.peer_metadata_size = ehs->metadata_size;

            if (!meta_.has_value() && ehs->metadata_size > 0U && ehs->ut_metadata_id.has_value()) {
                if (!metadata_fetcher_) {
                    metadata_fetcher_ = std::make_unique<MetadataFetcher>(info_hash_v1_, info_hash_v2_);
                }
                metadata_fetcher_->SetTotalSize(ehs->metadata_size);
                const auto reqs = metadata_fetcher_->PickRequests(peer.Id(), 4U);
                for (std::uint32_t idx : reqs) {
                    peer.QueueMessage(WireExtended{
                        *ehs->ut_metadata_id,
                        EncodeMetadataRequest(idx)
                    });
                }
            }
            return;
        }
        if (m->ext_id == kLocalUtMetadataId) {
            auto mmsg = ParseMetadataMessage(m->payload);
            if (!mmsg) return;
            if (mmsg->type == MetadataMsgType::Request) {
                if (!peer.peer_ut_metadata_id.has_value()) return;
                if (!meta_.has_value()) {
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_metadata_id,
                        EncodeMetadataReject(mmsg->piece)
                    });
                    return;
                }
                const std::uint64_t off =
                    static_cast<std::uint64_t>(mmsg->piece) * kMetadataPieceSize;
                if (off >= meta_->raw_info_bytes.size()) {
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_metadata_id,
                        EncodeMetadataReject(mmsg->piece)
                    });
                    return;
                }
                const std::size_t len = std::min<std::size_t>(
                    kMetadataPieceSize,
                    meta_->raw_info_bytes.size() - static_cast<std::size_t>(off)
                );
                peer.QueueMessage(WireExtended{
                    *peer.peer_ut_metadata_id,
                    EncodeMetadataData(
                        mmsg->piece,
                        static_cast<std::uint32_t>(meta_->raw_info_bytes.size()),
                        std::span<const std::byte>(
                            meta_->raw_info_bytes.data() + off,
                            len
                        )
                    )
                });
            } else if (mmsg->type == MetadataMsgType::Data && !meta_.has_value() && metadata_fetcher_) {
                auto done = metadata_fetcher_->OnPieceData(mmsg->piece, mmsg->data);
                if (done.has_value() && done->has_value()) {
                    InitializeWithMeta(std::move(**done), {});
                } else if (peer.peer_ut_metadata_id.has_value()) {
                    const auto reqs = metadata_fetcher_->PickRequests(peer.Id(), 4U);
                    for (std::uint32_t idx : reqs) {
                        peer.QueueMessage(WireExtended{
                            *peer.peer_ut_metadata_id,
                            EncodeMetadataRequest(idx)
                        });
                    }
                }
            } else if (mmsg->type == MetadataMsgType::Reject && metadata_fetcher_) {
                metadata_fetcher_->CancelPeer(peer.Id());
            }
            return;
        }
        if (m->ext_id == kLocalUtPexId) {
            if (IsPrivate() || !settings_->enable_pex) {
                return;
            }
            auto pex = ParsePexMessage(m->payload);
            if (pex.has_value()) {
                AddCandidatePeers(pex->added);
            }
        }
        return;
    }
    if (const auto* m = std::get_if<WireHashRequest>(&msg)) {
        if (!meta_.has_value() || !meta_->HasV2() || !picker_) {
            peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
            return;
        }
        const TorrentFileEntry* file = nullptr;
        for (const auto& f : meta_->files) {
            if (!f.is_pad && f.pieces_root.has_value() && *f.pieces_root == m->pieces_root) {
                file = &f;
                break;
            }
        }
        if (file == nullptr) {
            peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
            return;
        }
        const std::uint32_t pl_height = PieceLayerHeight(meta_->piece_length);
        const std::uint32_t fpieces = static_cast<std::uint32_t>(
            (file->length + meta_->piece_length - 1ULL) / meta_->piece_length
        );
        if (m->base_layer == pl_height) {
            const auto pl_it = meta_->piece_layers.find(m->pieces_root);
            if (pl_it == meta_->piece_layers.end() || m->index >= fpieces) {
                peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
                return;
            }
            const auto& layer = pl_it->second;
            const std::uint32_t avail = static_cast<std::uint32_t>(
                std::min<std::size_t>(m->length, layer.size() - m->index)
            );
            std::vector<Sha256Hash> out_hashes(
                layer.begin() + m->index,
                layer.begin() + m->index + avail
            );
            const std::uint32_t span = NextPow2U32(avail);
            while (out_hashes.size() < span) {
                out_hashes.push_back(MerkleZeroHash(pl_height));
            }
            if (m->proof_layers > 0U) {
                const auto uncles = BuildUncleProof(layer, pl_height, m->index, span, m->proof_layers);
                out_hashes.insert(out_hashes.end(), uncles.begin(), uncles.end());
            }
            peer.QueueMessage(WireHashes{
                m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers, std::move(out_hashes)
            });
            return;
        }
        if (m->base_layer == 0U) {
            const std::uint32_t blocks_per_piece = std::max(1U, meta_->piece_length / kMerkleBlockSize);
            const std::uint32_t local_piece = m->index / blocks_per_piece;
            const std::uint32_t global_piece = file->first_piece + local_piece;
            if (local_piece >= fpieces || global_piece >= picker_->HavePieces().size() ||
                !picker_->HavePieces()[global_piece]) {
                peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
                return;
            }
            const std::uint64_t tag = next_hash_req_tag_++;
            outbound_block_hash_reqs_.emplace(tag, OutboundBlockHashReq{
                peer.Id(), m->pieces_root, m->index, m->length, m->proof_layers
            });
            disk_->AsyncComputePieceBlockHashes(id_, global_piece, tag);
            return;
        }
        peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
        return;
    }
    if (const auto* m = std::get_if<WireHashes>(&msg)) {
        if (!meta_.has_value() || !meta_->HasV2()) {
            return;
        }
        const std::uint32_t pl_height = PieceLayerHeight(meta_->piece_length);
        if (m->base_layer == pl_height) {
            for (std::size_t idx = 0; idx < pending_layer_reqs_.size(); ++idx) {
                auto& req = pending_layer_reqs_[idx];
                if (req.pieces_root != m->pieces_root || !req.in_flight || req.next_index != m->index) {
                    continue;
                }
                req.in_flight = false;
                const std::uint32_t remaining = req.piece_count - req.next_index;
                const std::uint32_t take = std::min(remaining, m->length);
                const std::uint32_t data_cnt = std::min<std::uint32_t>(
                    static_cast<std::uint32_t>(m->hashes.size()),
                    std::min(m->length, NextPow2U32(take))
                );
                const auto data_span = std::span<const Sha256Hash>(m->hashes.data(), data_cnt);
                const auto uncle_span = std::span<const Sha256Hash>(
                    m->hashes.data() + data_cnt,
                    m->hashes.size() - data_cnt
                );
                if (!uncle_span.empty() &&
                    !VerifyMerkleProof(req.pieces_root, pl_height, m->index, data_span, uncle_span)) {
                    break;
                }
                for (std::uint32_t k = 0; k < take && k < data_cnt; ++k) {
                    req.collected.push_back(m->hashes[k]);
                }
                req.next_index += take;
                if (req.next_index >= req.piece_count) {
                    if (ComputeFileRootFromPieceLayer(req.collected, meta_->piece_length) == req.pieces_root) {
                        meta_->piece_layers.emplace(req.pieces_root, std::move(req.collected));
                        pending_layer_reqs_.erase(pending_layer_reqs_.begin() + static_cast<std::ptrdiff_t>(idx));
                        disk_->AsyncUpdatePieceLayers(id_, meta_->piece_layers);
                        RequestMissingPieceLayers(peer);
                    } else {
                        req.next_index = 0;
                        req.collected.clear();
                    }
                } else {
                    RequestMissingPieceLayers(peer);
                }
                break;
            }
            return;
        }
        if (m->base_layer == 0U && picker_) {
            const std::uint32_t blocks_per_piece = std::max(1U, meta_->piece_length / kMerkleBlockSize);
            for (auto it = pending_block_recovery_.begin(); it != pending_block_recovery_.end(); ++it) {
                const auto& rec = it->second;
                if (rec.pieces_root != m->pieces_root) {
                    continue;
                }
                const auto fidx = meta_->FileIndexForPiece(rec.piece);
                if (!fidx) {
                    continue;
                }
                const std::uint32_t local_piece = rec.piece - meta_->files[*fidx].first_piece;
                if (m->index != local_piece * blocks_per_piece) {
                    continue;
                }
                const std::size_t expected_blocks = rec.local_block_hashes.size();
                if (m->hashes.size() < expected_blocks) {
                    continue;
                }
                const auto remote_blocks = std::span<const Sha256Hash>(m->hashes.data(), expected_blocks);
                if (ComputePieceRootFromBlocks(remote_blocks, meta_->piece_length, rec.pad_to_piece_length) !=
                    rec.expected_piece_root) {
                    continue;
                }
                std::vector<std::uint32_t> failed_offsets;
                for (std::size_t b = 0; b < expected_blocks; ++b) {
                    if (remote_blocks[b] != rec.local_block_hashes[b]) {
                        failed_offsets.push_back(static_cast<std::uint32_t>(b * kMerkleBlockSize));
                    }
                }
                const std::uint32_t piece = rec.piece;
                pending_block_recovery_.erase(it);
                if (failed_offsets.empty()) {
                    picker_->MarkPieceFailed(piece);
                } else {
                    picker_->MarkBlocksFailed(piece, failed_offsets);
                }
                std::vector<std::uint64_t> ids;
                for (const auto& [pid, _] : peers_) ids.push_back(pid);
                for (std::uint64_t pid : ids) {
                    if (auto pit = peers_.find(pid); pit != peers_.end()) {
                        FillPipeline(*pit->second);
                        FlushAndUpdatePeer(*pit->second);
                    }
                }
                break;
            }
        }
        return;
    }
    if (const auto* m = std::get_if<WireHashReject>(&msg)) {
        for (auto& req : pending_layer_reqs_) {
            if (req.pieces_root == m->pieces_root && req.in_flight && req.peer_id == peer.Id()) {
                req.in_flight = false;
            }
        }
        if (picker_) {
            std::vector<std::uint32_t> fallbacks;
            for (const auto& [piece, rec] : pending_block_recovery_) {
                if (rec.pieces_root == m->pieces_root && rec.peer_id == peer.Id()) {
                    fallbacks.push_back(piece);
                }
            }
            for (std::uint32_t piece : fallbacks) {
                pending_block_recovery_.erase(piece);
                picker_->MarkPieceFailed(piece);
            }
        }
    }
}

void TorrentSession::UpdateInterest(PeerConnection& peer) {
    if (!picker_) {
        return;
    }
    const auto& my_have = picker_->HavePieces();
    const auto& peer_have = peer.PeerPieces();
    bool need_any = false;
    for (std::size_t i = 0; i < my_have.size() && i < peer_have.size(); ++i) {
        if (!my_have[i] && peer_have[i]) {
            need_any = true;
            break;
        }
    }
    if (need_any != peer.am_interested) {
        peer.am_interested = need_any;
        peer.QueueMessage(need_any ? WireMessage{WireInterested{}} : WireMessage{WireNotInterested{}});
    }
}

void TorrentSession::FillPipeline(PeerConnection& peer) {
    if (!picker_ || state_ != TorrentState::Downloading || peer.peer_choking || !peer.am_interested) {
        return;
    }
    if (peer.outbound_requests.size() >= kRequestPipelineDepth) {
        return;
    }
    const std::size_t slots = kRequestPipelineDepth - peer.outbound_requests.size();
    const auto blocks = picker_->PickNextBlocks(peer.Id(), peer.PeerPieces(), slots);
    for (const auto& blk : blocks) {
        peer.outbound_requests.push_back(blk);
        peer.QueueMessage(WireRequest{blk.piece, blk.offset, blk.length});
    }
}

void TorrentSession::FlushAndUpdatePeer(PeerConnection& peer) {
    if (peer.State() == PeerState::Closing) {
        return;
    }
    if (peer.HasPendingWrite()) {
        if (!peer.FlushSend()) {
            RemovePeer(peer.Id());
            return;
        }
    }
    if (peers_.contains(peer.Id()) && peer.NativeHandle() != kInvalidSocket) {
        (void)poller_->Update(peer.NativeHandle(), peer.DesiredPollEvents());
    }
}

void TorrentSession::BroadcastHave(std::uint32_t piece) {
    std::vector<std::uint64_t> ids;
    ids.reserve(peers_.size());
    for (const auto& [pid, _] : peers_) {
        ids.push_back(pid);
    }
    for (std::uint64_t pid : ids) {
        if (auto it = peers_.find(pid); it != peers_.end() && it->second->State() == PeerState::Active) {
            it->second->QueueMessage(WireHave{piece});
            UpdateInterest(*it->second);
            FlushAndUpdatePeer(*it->second);
        }
    }
}

void TorrentSession::RemovePeer(std::uint64_t peer_id) {
    const auto pit = peers_.find(peer_id);
    if (pit == peers_.end()) {
        return;
    }
    const PeerConnection& pc = *pit->second;
    const bool mse_fallback = !pc.IsIncoming() &&
        pc.State() == PeerState::MseHandshaking &&
        settings_->encryption == EncryptionPolicy::Prefer &&
        mse_failed_endpoints_.insert(pc.RemoteEndpoint()).second;
    const Endpoint ep = pc.RemoteEndpoint();
    const NativeSocketHandle h = pc.NativeHandle();
    if (metadata_fetcher_) {
        metadata_fetcher_->CancelPeer(peer_id);
    }
    for (auto& req : pending_layer_reqs_) {
        if (req.in_flight && req.peer_id == peer_id) {
            req.in_flight = false;
        }
    }
    if (picker_) {
        std::vector<std::uint32_t> rec_fail;
        for (const auto& [piece, rec] : pending_block_recovery_) {
            if (rec.peer_id == peer_id) {
                rec_fail.push_back(piece);
            }
        }
        for (std::uint32_t piece : rec_fail) {
            pending_block_recovery_.erase(piece);
            picker_->MarkPieceFailed(piece);
        }
        picker_->CancelPeerRequests(peer_id);
        picker_->OnPeerRemoved(pc.PeerPieces());
    }
    if (h != kInvalidSocket) {
        (void)poller_->Remove(h);
        handle_to_peer_.erase(h);
    }
    pit->second->Close();
    peers_.erase(pit);
    if (mse_fallback) {
        candidate_peers_.push_front(ep);
    }
}

void TorrentSession::ShutdownAllPeers() {
    for (auto& [_, peer] : peers_) {
        if (peer->NativeHandle() != kInvalidSocket) {
            (void)poller_->Remove(peer->NativeHandle());
        }
        peer->Close();
    }
    handle_to_peer_.clear();
    peers_.clear();
}

void TorrentSession::OnDiskCompletion(const DiskCompletion& comp) {
    if (const auto* vr = std::get_if<DiskVerifyResult>(&comp)) {
        if (!picker_) return;
        if (vr->passed) {
            picker_->MarkPieceVerified(vr->piece);
            BroadcastHave(vr->piece);
            if (uses_incomplete_ext_) {
                FinalizeCompletedFilesForPiece(vr->piece);
            }
            if (picker_->IsComplete() && state_ == TorrentState::Downloading) {
                state_ = TorrentState::Seeding;
                disk_->AsyncFlushTorrent(id_);
                if (uses_incomplete_ext_) {
                    pending_finalize_ = true;
                    disk_->AsyncFinalizeTorrent(id_);
                } else if (!final_save_path_.empty() && final_save_path_ != save_path_) {
                    MoveStorage(final_save_path_);
                } else {
                    EmitCompletionNotice();
                }
            }
        } else {
            bool recovery_sent = false;
            if (meta_.has_value() && meta_->HasV2() && !vr->block_hashes.empty() &&
                !pending_block_recovery_.contains(vr->piece)) {
                if (const auto fidx = meta_->FileIndexForPiece(vr->piece);
                    fidx.has_value() && meta_->files[*fidx].pieces_root.has_value()) {
                    const auto& file = meta_->files[*fidx];
                    const std::uint32_t local_piece = vr->piece - file.first_piece;
                    std::optional<Sha256Hash> expected_piece_root;
                    if (file.length <= meta_->piece_length) {
                        expected_piece_root = *file.pieces_root;
                    } else if (const auto pl_it = meta_->piece_layers.find(*file.pieces_root);
                               pl_it != meta_->piece_layers.end() && local_piece < pl_it->second.size()) {
                        expected_piece_root = pl_it->second[local_piece];
                    }
                    if (expected_piece_root.has_value()) {
                        for (auto& [pid, p] : peers_) {
                            if (p->State() == PeerState::Active && p->peer_supports_v2 &&
                                p->PeerHasPiece(vr->piece)) {
                                const std::uint32_t blocks_per_piece =
                                    std::max(1U, meta_->piece_length / kMerkleBlockSize);
                                const std::uint32_t req_len =
                                    NextPow2U32(static_cast<std::uint32_t>(vr->block_hashes.size()));
                                p->QueueMessage(WireHashRequest{
                                    *file.pieces_root,
                                    0U,
                                    local_piece * blocks_per_piece,
                                    req_len,
                                    0U
                                });
                                FlushAndUpdatePeer(*p);
                                pending_block_recovery_.emplace(vr->piece, PendingBlockRecovery{
                                    .piece = vr->piece,
                                    .pieces_root = *file.pieces_root,
                                    .expected_piece_root = *expected_piece_root,
                                    .pad_to_piece_length = (file.length > meta_->piece_length),
                                    .local_block_hashes = vr->block_hashes,
                                    .peer_id = pid,
                                    .sent_at = std::chrono::steady_clock::now()
                                });
                                recovery_sent = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (!recovery_sent) {
                picker_->MarkPieceFailed(vr->piece);
                std::vector<std::uint64_t> ids;
                for (const auto& [pid, _] : peers_) ids.push_back(pid);
                for (std::uint64_t pid : ids) {
                    if (auto it = peers_.find(pid); it != peers_.end()) {
                        FillPipeline(*it->second);
                        FlushAndUpdatePeer(*it->second);
                    }
                }
            }
        }
        return;
    }

    if (const auto* bhr = std::get_if<DiskBlockHashesResult>(&comp)) {
        const auto req_it = outbound_block_hash_reqs_.find(bhr->request_tag);
        if (req_it == outbound_block_hash_reqs_.end()) {
            return;
        }
        const OutboundBlockHashReq req = req_it->second;
        outbound_block_hash_reqs_.erase(req_it);
        const auto pit = peers_.find(req.peer_id);
        if (pit == peers_.end() || pit->second->State() != PeerState::Active) {
            return;
        }
        if (!bhr->block_hashes.has_value() || bhr->block_hashes->empty()) {
            pit->second->QueueMessage(WireHashReject{
                req.pieces_root, 0U, req.index, req.length, req.proof_layers
            });
            FlushAndUpdatePeer(*pit->second);
            return;
        }
        auto hashes = *bhr->block_hashes;
        const std::uint32_t span = NextPow2U32(static_cast<std::uint32_t>(hashes.size()));
        while (hashes.size() < span) {
            hashes.push_back(MerkleZeroHash(0U));
        }
        pit->second->QueueMessage(WireHashes{
            req.pieces_root, 0U, req.index, req.length, req.proof_layers, std::move(hashes)
        });
        FlushAndUpdatePeer(*pit->second);
        return;
    }

    if (const auto* rr = std::get_if<DiskReadResult>(&comp)) {
        if (!rr->data.has_value()) {
            return;
        }
        const auto pit = peers_.find(rr->request_tag);
        if (pit == peers_.end() || pit->second->State() != PeerState::Active ||
            pit->second->am_choking) {
            return;
        }
        const std::size_t n = rr->data->size();
        pit->second->RecordUploadBytes(n);
        uploaded_bytes_ += n;
        pit->second->QueueMessage(WirePiece{rr->piece, rr->offset, *rr->data});
        (void)pit->second->FlushSend();
        (void)poller_->Update(pit->second->NativeHandle(), pit->second->DesiredPollEvents());
        return;
    }

    if (const auto* cr = std::get_if<DiskCheckResult>(&comp)) {
        if (!meta_.has_value() || !cr->have_pieces.has_value()) {
            state_ = TorrentState::Error;
            error_message_ = "Failed checking existing torrent files";
            return;
        }
        picker_ = std::make_unique<PiecePicker>(
            *meta_,
            *cr->have_pieces,
            file_priorities_,
            sequential_
        );
        if (!resume_after_check_) {
            state_ = TorrentState::Paused;
            announced_completed_ = picker_->IsComplete();
            return;
        }
        state_ = picker_->IsComplete() ? TorrentState::Seeding : TorrentState::Downloading;
        announced_completed_ = picker_->IsComplete();
        std::vector<std::uint64_t> ids;
        for (const auto& [pid, _] : peers_) ids.push_back(pid);
        for (std::uint64_t pid : ids) {
            if (auto it = peers_.find(pid); it != peers_.end() && it->second->State() == PeerState::Active) {
                SendBitfield(*it->second);
                UpdateInterest(*it->second);
                FillPipeline(*it->second);
                FlushAndUpdatePeer(*it->second);
            }
        }
        return;
    }
    if (const auto* fr = std::get_if<DiskFinalizeResult>(&comp)) {
        if (fr->error.has_value()) {
            state_ = TorrentState::Error;
            error_message_ = fr->error->message;
            return;
        }
        if (pending_finalize_) {
            pending_finalize_ = false;
            uses_incomplete_ext_ = false;
            if (!final_save_path_.empty() && final_save_path_ != save_path_) {
                MoveStorage(final_save_path_);
            } else {
                EmitCompletionNotice();
            }
        }
        return;
    }

    if (const auto* mr = std::get_if<DiskMoveResult>(&comp)) {
        if (mr->error.has_value()) {
            state_ = TorrentState::Error;
            error_message_ = mr->error->message;
            return;
        }
        save_path_ = mr->new_save_path;
        if (!final_save_path_.empty() && save_path_ == final_save_path_) {
            final_save_path_.clear();
        }
        if (!resume_after_move_) {
            state_ = TorrentState::Paused;
        } else if (picker_ && picker_->IsComplete()) {
            state_ = TorrentState::Seeding;
            EmitCompletionNotice();
        } else {
            state_ = TorrentState::Downloading;
            next_announce_ = std::chrono::steady_clock::now();
        }
    }
}

void TorrentSession::OnTrackerResult(const TrackerAnnounceResult& res) {
    if (res.response.has_value()) {
        announce_interval_sec_ = std::max<std::uint32_t>(15U, res.response->interval_sec);
        next_announce_ = std::chrono::steady_clock::now() +
                         std::chrono::seconds(announce_interval_sec_);
        AddCandidatePeers(res.response->peers);
        for (auto& ts : tracker_statuses_) {
            if (ts.url == res.tracker_url) {
                ts.status = "Working";
                ts.seeders = res.response->seeders;
                ts.leechers = res.response->leechers;
                break;
            }
        }
    } else {
        next_announce_ = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (auto& ts : tracker_statuses_) {
            if (ts.url == res.tracker_url) {
                ts.status = res.response.error().message;
                break;
            }
        }
    }
}

void TorrentSession::RequestTrackerAnnounce(TrackerEvent event, std::uint16_t listen_port) {
    if (tracker_tiers_.empty()) {
        return;
    }
    TrackerAnnounceRequest req{};
    req.info_hash = info_hash_;
    req.peer_id = local_peer_id_;
    req.port = listen_port;
    req.uploaded = uploaded_bytes_;
    req.downloaded = downloaded_bytes_;
    req.left = ComputeLeftBytes();
    req.event = event;
    req.numwant = 50U;
    trackers_->RequestAnnounce(id_, req);
    if (const auto sec = SecondarySwarmHash(); sec.has_value()) {
        req.info_hash = *sec;
        trackers_->RequestAnnounce(id_, req);
    }
}

std::uint64_t TorrentSession::ComputeLeftBytes() const noexcept {
    if (!meta_.has_value() || !picker_) {
        return 16384ULL;
    }
    const auto& have = picker_->HavePieces();
    std::uint64_t left = 0ULL;
    for (std::uint32_t i = 0; i < meta_->PieceCount(); ++i) {
        if (!have[i]) {
            left += meta_->PieceSize(i);
        }
    }
    return left;
}

void TorrentSession::PumpWebSeeds(std::chrono::steady_clock::time_point now) {
    if (web_seed_manager_ == nullptr || !meta_.has_value() || !picker_ ||
        state_ != TorrentState::Downloading) {
        return;
    }
    const std::uint32_t plen = meta_->piece_length;
    if (plen == 0U) {
        return;
    }
    for (auto& ws : web_seeds_) {
        if (ws.in_flight || now < ws.retry_after) {
            continue;
        }
        const bool throttled =
            (dl_limiter_.LimitBytesPerSec() > 0ULL && dl_limiter_.TryConsume(0U) == 0U) ||
            (global_dl_limiter_ != nullptr && global_dl_limiter_->LimitBytesPerSec() > 0ULL &&
             global_dl_limiter_->TryConsume(0U) == 0U);
        if (throttled) {
            break;
        }
        auto piece = picker_->PickWholePieceForWebSeed(ws.virtual_peer_id);
        if (!piece.has_value()) {
            break;
        }
        ws.in_flight = true;
        ws.active_piece = *piece;
        ws.status = "Downloading";
        web_seed_manager_->RequestPiece(id_, ws.url, *meta_, *piece);
    }
}

void TorrentSession::OnWebSeedResult(const WebSeedPieceResult& res) {
    auto it = std::ranges::find_if(web_seeds_, [&](const WebSeedEntry& e) {
        return e.url == res.url && e.in_flight && e.active_piece == res.piece;
    });
    if (it == web_seeds_.end()) {
        return;
    }
    it->in_flight = false;

    if (!res.data.has_value() || !picker_ || !meta_.has_value() ||
        state_ != TorrentState::Downloading) {
        if (picker_) {
            picker_->CancelPieceRequests(res.piece, it->virtual_peer_id);
        }
        it->status = res.data.has_value() ? "Idle" : res.data.error().message;
        ++it->failures;
        const std::uint32_t shift = std::min<std::uint32_t>(it->failures - 1U, 5U);
        it->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(2U << shift);
        return;
    }

    const auto& bytes = *res.data;
    it->failures = 0U;
    it->status = "Downloading";
    it->downloaded_bytes += bytes.size();
    it->bytes_window += bytes.size();
    downloaded_bytes_ += bytes.size();
    (void)AllowedDownloadBytes(bytes.size());

    bool ready_verify = false;
    for (std::uint32_t off = 0U; off < bytes.size(); off += kBlockSize) {
        const std::uint32_t len =
            std::min<std::uint32_t>(kBlockSize, static_cast<std::uint32_t>(bytes.size() - off));
        std::vector<std::byte> block_vec(
            bytes.begin() + static_cast<std::ptrdiff_t>(off),
            bytes.begin() + static_cast<std::ptrdiff_t>(off + len)
        );
        disk_->AsyncWriteBlock(id_, res.piece, off, std::move(block_vec));
        if (picker_->MarkBlockReceived(res.piece, off)) {
            ready_verify = true;
        }
    }
    if (ready_verify) {
        disk_->AsyncVerifyPiece(id_, res.piece);
    }
}

void TorrentSession::OnTick(
    std::chrono::steady_clock::time_point now,
    std::uint16_t listen_port,
    RateLimiter& global_dl_limiter,
    RateLimiter& global_ul_limiter
) {
    global_dl_limiter_ = &global_dl_limiter;
    global_ul_limiter_ = &global_ul_limiter;
    dl_limiter_.Refill(now);
    ul_limiter_.Refill(now);

    if (state_ == TorrentState::Paused || state_ == TorrentState::Queued ||
        state_ == TorrentState::Error) {
        last_tick_ = now;
        return;
    }

    const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
    if (elapsed >= 0.25) {
        if (state_ == TorrentState::Seeding) {
            seeding_accum_sec_ += elapsed;
            if (seeding_accum_sec_ >= 1.0) {
                const auto whole = static_cast<std::uint64_t>(seeding_accum_sec_);
                seeding_seconds_ += whole;
                seeding_accum_sec_ -= static_cast<double>(whole);
            }
        }
        double dl_sum = 0.0;
        double ul_sum = 0.0;
        for (auto& [_, peer] : peers_) {
            peer->TickRates(elapsed);
            dl_sum += peer->DownloadRateBps();
            ul_sum += peer->UploadRateBps();
            if (!peer->peer_choking && !peer->outbound_requests.empty() &&
                now - peer->last_piece_time > std::chrono::seconds(60)) {
                peer->snubbed = true;
            }
            if (peer->State() == PeerState::Active &&
                now - peer->last_tx_time > std::chrono::seconds(90)) {
                peer->QueueMessage(WireKeepAlive{});
            }
        }
        for (auto& ws : web_seeds_) {
            const double inst = static_cast<double>(ws.bytes_window) / elapsed;
            ws.download_bps = 0.6 * ws.download_bps + 0.4 * inst;
            ws.bytes_window = 0U;
            dl_sum += ws.download_bps;
        }
        total_dl_bps_ = dl_sum;
        total_ul_bps_ = ul_sum;
        last_tick_ = now;
    }

    std::vector<std::uint64_t> mse_timed_out;
    for (auto& [pid, peer] : peers_) {
        if (peer->State() == PeerState::MseHandshaking &&
            now - peer->last_rx_time >= std::chrono::seconds(4)) {
            mse_timed_out.push_back(pid);
            continue;
        }
        if (peer->NativeHandle() != kInvalidSocket) {
            (void)poller_->Update(peer->NativeHandle(), peer->DesiredPollEvents());
        }
    }
    for (std::uint64_t pid : mse_timed_out) {
        RemovePeer(pid);
    }
    for (auto& req : pending_layer_reqs_) {
        if (req.in_flight && now - req.sent_at >= std::chrono::seconds(5)) {
            req.in_flight = false;
        }
    }
    if (picker_ && !pending_block_recovery_.empty()) {
        std::vector<std::uint32_t> rec_timed_out;
        for (const auto& [piece, rec] : pending_block_recovery_) {
            if (now - rec.sent_at >= std::chrono::seconds(5)) {
                rec_timed_out.push_back(piece);
            }
        }
        for (std::uint32_t piece : rec_timed_out) {
            pending_block_recovery_.erase(piece);
            picker_->MarkPieceFailed(piece);
        }
    }

    if (now >= next_announce_ && state_ != TorrentState::Checking) {
        TrackerEvent ev = TrackerEvent::None;
        if (!announced_started_) {
            ev = TrackerEvent::Started;
            announced_started_ = true;
        } else if (state_ == TorrentState::Seeding && !announced_completed_) {
            ev = TrackerEvent::Completed;
            announced_completed_ = true;
        }
        RequestTrackerAnnounce(ev, listen_port);
        next_announce_ = now + std::chrono::seconds(announce_interval_sec_);
    }

    StartOutgoingConnections();
    PumpVirtualTransports(now, listen_port);
    PumpWebSeeds(now);

    if (now >= next_pex_ && !IsPrivate() && settings_->enable_pex) {
        next_pex_ = now + std::chrono::seconds(60);
        const auto eps = ConnectedPeerEndpoints();
        if (auto pex_msg = pex_state_.BuildDeltaMessage(eps); pex_msg.has_value()) {
            for (auto& [_, peer] : peers_) {
                if (peer->State() == PeerState::Active && peer->peer_ut_pex_id.has_value()) {
                    peer->QueueMessage(WireExtended{*peer->peer_ut_pex_id, *pex_msg});
                    FlushAndUpdatePeer(*peer);
                }
            }
        }
    }

    if (now >= next_choke_) {
        std::vector<ChokerPeerSnapshot> snaps;
        snaps.reserve(peers_.size());
        for (const auto& [pid, p] : peers_) {
            if (p->State() == PeerState::Active) {
                snaps.push_back(ChokerPeerSnapshot{
                    .id = pid,
                    .peer_interested = p->peer_interested,
                    .currently_choked = p->am_choking,
                    .snubbed = p->snubbed,
                    .download_bps = p->DownloadRateBps(),
                    .upload_bps = p->UploadRateBps()
                });
            }
        }
        const auto dec = choker_.Evaluate(snaps, state_ == TorrentState::Seeding, 4U);
        for (std::uint64_t uid : dec.to_unchoke) {
            if (auto it = peers_.find(uid); it != peers_.end()) {
                it->second->am_choking = false;
                it->second->QueueMessage(WireUnchoke{});
                FlushAndUpdatePeer(*it->second);
            }
        }
        for (std::uint64_t cid : dec.to_choke) {
            if (auto it = peers_.find(cid); it != peers_.end()) {
                it->second->am_choking = true;
                it->second->QueueMessage(WireChoke{});
                FlushAndUpdatePeer(*it->second);
            }
        }
        next_choke_ = now + std::chrono::seconds(10);
    }

    if (state_ == TorrentState::Seeding) {
        const double eff_ratio =
            seed_ratio_override_ >= 0.0 ? seed_ratio_override_ : settings_->seed_ratio_limit;
        const std::uint64_t eff_time_min = seed_time_override_minutes_ >= 0
            ? static_cast<std::uint64_t>(seed_time_override_minutes_)
            : static_cast<std::uint64_t>(settings_->seed_time_limit_minutes);
        bool limit_reached = false;
        if (eff_ratio > 0.0 && downloaded_bytes_ > 0ULL) {
            const double ratio =
                static_cast<double>(uploaded_bytes_) / static_cast<double>(downloaded_bytes_);
            if (ratio >= eff_ratio) {
                limit_reached = true;
            }
        }
        if (eff_time_min > 0ULL && seeding_seconds_ >= eff_time_min * 60ULL) {
            limit_reached = true;
        }
        if (limit_reached) {
            Pause();
        }
    }
}

void TorrentSession::FinalizeCompletedFilesForPiece(std::uint32_t piece) {
    if (!meta_.has_value() || !picker_ || meta_->piece_length == 0U) {
        return;
    }
    const auto& have = picker_->HavePieces();
    const PieceMapper mapper(*meta_);
    for (const auto& sl : mapper.MapPieceRange(piece, 0U, meta_->PieceSize(piece))) {
        const std::size_t fi = sl.file_index;
        if (fi >= meta_->files.size()) {
            continue;
        }
        const auto& f = meta_->files[fi];
        if (f.length == 0ULL) {
            disk_->AsyncFinalizeFile(id_, fi);
            continue;
        }
        const auto first_p = static_cast<std::uint32_t>(f.offset / meta_->piece_length);
        const auto last_p = static_cast<std::uint32_t>((f.offset + f.length - 1ULL) / meta_->piece_length);
        bool all_have = true;
        for (std::uint32_t p = first_p; p <= last_p; ++p) {
            if (p >= have.size() || !have[p]) {
                all_have = false;
                break;
            }
        }
        if (all_have) {
            disk_->AsyncFinalizeFile(id_, fi);
        }
    }
}

void TorrentSession::EmitCompletionNotice() {
    if (completion_notified_) {
        return;
    }
    completion_notified_ = true;
    if (!on_completed_) {
        return;
    }
    std::filesystem::path content = save_path_;
    if (meta_.has_value() && !meta_->name.empty()) {
        content /= meta_->name;
    }
    on_completed_(CompletionNotice{
        .torrent_id = id_,
        .name = display_name_,
        .content_path = content.string(),
        .save_path = save_path_.string(),
        .info_hash_hex = ToHex(info_hash_),
        .category = category_,
        .tags = tags_
    });
}

std::vector<Endpoint> TorrentSession::ConnectedPeerEndpoints() const {
    std::vector<Endpoint> eps;
    eps.reserve(peers_.size());
    for (const auto& [_, peer] : peers_) {
        if (peer->State() == PeerState::Active) {
            eps.push_back(peer->RemoteEndpoint());
        }
    }
    return eps;
}

ResumeData TorrentSession::BuildResumeData() const {
    ResumeData res;
    res.info_hash = info_hash_;
    res.info_hash_v2 = info_hash_v2_;
    if (meta_.has_value()) {
        res.piece_layers = meta_->piece_layers;
    }
    res.name = display_name_;
    res.save_path = save_path_.string();
    if (picker_) {
        res.have_pieces = picker_->HavePieces();
    }
    res.file_priorities = file_priorities_;
    res.uploaded_bytes = uploaded_bytes_;
    res.downloaded_bytes = downloaded_bytes_;
    res.paused = user_paused_ || (state_ == TorrentState::Paused);
    res.sequential = sequential_;
    res.category = category_;
    res.tags = tags_;
    res.queue_position = queue_position_;
    res.seeding_seconds = seeding_seconds_;
    res.download_limit_bps = dl_limiter_.LimitBytesPerSec();
    res.upload_limit_bps = ul_limiter_.LimitBytesPerSec();
    res.seed_ratio_override = seed_ratio_override_;
    res.seed_time_override_minutes = seed_time_override_minutes_;
    res.final_save_path = final_save_path_.string();
    res.uses_incomplete_ext = uses_incomplete_ext_;
    for (const auto& ws : web_seeds_) {
        res.web_seeds.push_back(ws.url);
    }
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            res.trackers.push_back(url);
        }
    }
    res.saved_unix_time = static_cast<std::int64_t>(std::time(nullptr));
    return res;
}

TorrentSnapshot TorrentSession::BuildSnapshot() const {
    TorrentSnapshot snap;
    snap.id = id_;
    if (meta_.has_value()) {
        snap.version = meta_->version;
    } else if (info_hash_v1_.has_value() && info_hash_v2_.has_value()) {
        snap.version = TorrentVersion::Hybrid;
    } else if (info_hash_v2_.has_value()) {
        snap.version = TorrentVersion::V2;
    }
    snap.info_hash_hex = ToHex(info_hash_);
    snap.info_hash_v2_hex = info_hash_v2_.has_value() ? ToHex(*info_hash_v2_) : std::string{};
    std::vector<std::string> flat_trackers;
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            flat_trackers.push_back(url);
        }
    }
    snap.magnet_uri = FormatMagnetUri(info_hash_v1_, info_hash_v2_, display_name_, flat_trackers);
    snap.name = display_name_;
    snap.save_path = save_path_.string();
    snap.state = state_;
    snap.error_message = error_message_;
    snap.uploaded_bytes = uploaded_bytes_;
    snap.downloaded_bytes = downloaded_bytes_;
    snap.download_bps = total_dl_bps_;
    snap.upload_bps = total_ul_bps_;
    snap.download_limit_bps = dl_limiter_.LimitBytesPerSec();
    snap.upload_limit_bps = ul_limiter_.LimitBytesPerSec();
    snap.seed_ratio_override = seed_ratio_override_;
    snap.seed_time_override_minutes = seed_time_override_minutes_;
    snap.sequential = sequential_;
    snap.category = category_;
    snap.tags = tags_;
    snap.queue_position = queue_position_;
    snap.seeding_seconds = seeding_seconds_;
    snap.trackers = tracker_statuses_;
    for (const auto& ws : web_seeds_) {
        snap.web_seeds.push_back(WebSeedSnapshot{
            .url = ws.url,
            .status = ws.status,
            .download_bps = ws.download_bps,
            .downloaded_bytes = ws.downloaded_bytes
        });
    }

    if (meta_.has_value()) {
        snap.total_bytes = meta_->PayloadTotalBytes();
        snap.piece_count = meta_->PieceCount();
        snap.piece_length = meta_->piece_length;
        snap.is_private = meta_->is_private;
        if (picker_) {
            snap.have_pieces = picker_->HavePieces();
            snap.piece_availability = picker_->Availability();
            std::uint64_t wanted = 0;
            std::uint64_t verified = 0;
            const PieceMapper mapper(*meta_);
            for (std::uint32_t p = 0; p < meta_->PieceCount(); ++p) {
                if (mapper.IsPieceWanted(p, file_priorities_)) {
                    const std::uint32_t ps = meta_->PieceSize(p);
                    wanted += ps;
                    if (snap.have_pieces[p]) {
                        verified += ps;
                    }
                }
            }
            snap.wanted_bytes = wanted;
            snap.verified_bytes = verified;
            snap.progress = wanted == 0ULL
                ? 1.0
                : static_cast<double>(verified) / static_cast<double>(wanted);
            if (total_dl_bps_ > 1.0 && verified < wanted) {
                snap.eta_seconds = static_cast<std::int64_t>(
                    static_cast<double>(wanted - verified) / total_dl_bps_
                );
            }
        }
        for (std::size_t i = 0; i < meta_->files.size(); ++i) {
            const auto& f = meta_->files[i];
            if (f.is_pad) {
                continue;
            }
            const FilePriority prio =
                i < file_priorities_.size() ? file_priorities_[i] : FilePriority::Normal;
            std::uint64_t comp = 0;
            if (picker_ && meta_->piece_length > 0U && f.length > 0ULL) {
                const auto first_p = static_cast<std::uint32_t>(f.offset / meta_->piece_length);
                const auto last_p = static_cast<std::uint32_t>(
                    (f.offset + f.length - 1ULL) / meta_->piece_length
                );
                for (std::uint32_t p = first_p; p <= last_p; ++p) {
                    if (p < snap.have_pieces.size() && snap.have_pieces[p]) {
                        const std::uint64_t ps = static_cast<std::uint64_t>(p) * meta_->piece_length;
                        const std::uint64_t pe = ps + meta_->PieceSize(p);
                        const std::uint64_t ov_s = std::max(ps, f.offset);
                        const std::uint64_t ov_e = std::min(pe, f.offset + f.length);
                        if (ov_e > ov_s) {
                            comp += (ov_e - ov_s);
                        }
                    }
                }
            }
            snap.files.push_back(FileSnapshot{
                .relative_path = f.relative_path.generic_string(),
                .length = f.length,
                .completed_bytes = comp,
                .priority = prio
            });
        }
    }

    for (const auto& [_, p] : peers_) {
        if (p->State() != PeerState::Active && p->State() != PeerState::Handshaking) {
            continue;
        }
        ++snap.connected_peers;
        const std::size_t p_total = p->PeerPieces().size();
        const double p_prog = p_total == 0U
            ? 0.0
            : static_cast<double>(p->PeerHaveCount()) / static_cast<double>(p_total);
        if (p_total > 0U && p->PeerHaveCount() == p_total) {
            ++snap.connected_seeds;
        }
        snap.peers.push_back(PeerSnapshot{
            .address = p->RemoteEndpoint().ToString(),
            .client = p->ClientName(),
            .download_bps = p->DownloadRateBps(),
            .upload_bps = p->UploadRateBps(),
            .progress = p_prog,
            .encrypted = p->IsEncrypted(),
            .transport = p->Transport(),
            .choked_by_peer = p->peer_choking,
            .choking_peer = p->am_choking
        });
    }

    return snap;
}

} // namespace harbour
