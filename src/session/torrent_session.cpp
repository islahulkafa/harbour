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

TorrentSession::TorrentSession(TorrentId id, InfoHash info_hash, std::string display_name,
                               std::filesystem::path save_path,
                               std::vector<std::vector<std::string>> tracker_tiers,
                               std::array<std::byte, 20> local_peer_id,
                               const SessionSettings& settings, DiskManager& disk,
                               TrackerManager& trackers, Poller& poller)
    : id_(id), info_hash_(info_hash), info_hash_v1_(info_hash),
      display_name_(std::move(display_name)), save_path_(std::move(save_path)),
      tracker_tiers_(std::move(tracker_tiers)), local_peer_id_(local_peer_id), settings_(&settings),
      disk_(&disk), trackers_(&trackers), poller_(&poller), dl_limiter_(0), ul_limiter_(0) {
    added_unix_time_ = static_cast<std::int64_t>(std::time(nullptr));
    SyncTrackersFromTiers();
}

void TorrentSession::EnterSeeding() noexcept {
    state_ = TorrentState::Seeding;
    if (completed_unix_time_ == 0) {
        completed_unix_time_ = static_cast<std::int64_t>(std::time(nullptr));
    }
    const bool local_upload_only = !picker_ || picker_->HaveWantedCount() > 0U;
    if (!local_upload_only) {
        return;
    }
    const auto close_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    for (const auto& [_, peer] : peers_) {
        if (!peer || peer->State() != PeerState::Active) {
            continue;
        }
        if (peer->RemoteHandshake().SupportsExtensions()) {
            SendExtendedHandshake(*peer, 0U);
        }
        if (peer->peer_upload_only && !peer->seed_close_at.has_value()) {
            peer->seed_close_at = close_at;
        }
    }
}

void TorrentSession::HandleStorageFailure(const Error& err) {
    state_ = TorrentState::Error;
    error_message_ = err.message.empty() ? std::string("Storage write failed") : err.message;
    ShutdownAllPeers();
    if (on_log_) {
        on_log_(LogLevel::Error, LogCategory::Torrent,
                std::format("{}: {}", display_name_, error_message_));
    }
}

void TorrentSession::InitializeWithMeta(TorrentMeta meta, std::vector<FilePriority> priorities,
                                        std::optional<ResumeData> resume) {
    display_name_ = meta.name;
    if (!meta.tracker_tiers.empty() && tracker_tiers_.empty()) {
        tracker_tiers_ = meta.tracker_tiers;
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
        first_last_piece_priority_ = resume->first_last_piece_priority;
        super_seeding_ = resume->super_seeding;
        auto_tmm_ = resume->auto_tmm;
        if (!resume->name.empty()) {
            display_name_ = resume->name;
        }
        file_path_overrides_ = resume->file_path_overrides;
        have_valid_resume = true;
    }

    for (const auto& [fidx, rel_str] : file_path_overrides_) {
        if (fidx < meta.files.size() && !meta.files[fidx].is_pad) {
            if (auto safe = ValidateSafeRelativePath(rel_str)) {
                meta.files[fidx].relative_path = *safe;
            }
        }
    }

    if (resume.has_value()) {
        category_ = resume->category;
        tags_ = resume->tags;
        if (resume->queue_position > 0U) {
            queue_position_ = resume->queue_position;
        }
        if (resume->added_unix_time > 0) {
            added_unix_time_ = resume->added_unix_time;
        }
        completed_unix_time_ = resume->completed_unix_time;
        download_completion_pending_ = resume->completion_pending;
        seeding_seconds_ = resume->seeding_seconds;
        seed_ratio_override_ = resume->seed_ratio_override;
        seed_time_override_minutes_ = resume->seed_time_override_minutes;
        completion_mode_override_ =
            static_cast<CompletionModeOverride>(resume->completion_mode_override);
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
    SyncTrackersFromTiers();
    info_hash_v1_ = meta_->info_hash_v1;
    info_hash_v2_ = meta_->info_hash_v2;
    metadata_fetcher_.reset();
    InitMissingPieceLayers();
    picker_ = std::make_unique<PiecePicker>(*meta_, initial_have, file_priorities_, sequential_,
                                            first_last_piece_priority_);
    (void)disk_->RegisterTorrent(id_, *meta_, save_path_, file_priorities_, uses_incomplete_ext_,
                                 settings_->storage_staging.preallocate_files);

    if (web_seeds_.empty() && !meta_->web_seeds.empty()) {
        SetWebSeeds(meta_->web_seeds);
    }

    if (download_completion_pending_ && !have_valid_resume) {
        user_paused_ = resume->paused;
        resume_after_check_ = !user_paused_;
        state_ = TorrentState::Checking;
        disk_->AsyncCheckExistingData(id_);
    } else if (resume.has_value() && resume->paused) {
        user_paused_ = true;
        state_ = TorrentState::Paused;
    } else if (have_valid_resume) {
        user_paused_ = false;
        announced_completed_ = picker_->IsComplete();
        if (announced_completed_) {
            EnterSeeding();
        } else {
            state_ = TorrentState::Downloading;
        }
        if (super_seeding_ && state_ == TorrentState::Seeding) {
            EnsureSuperSeederInitialized();
        }
    } else {
        state_ = TorrentState::Checking;
        disk_->AsyncCheckExistingData(id_);
    }

    if (download_completion_pending_ && have_valid_resume) {
        download_completion_pending_ = picker_->IsComplete();
        if (download_completion_pending_) {
            BeginDownloadFinalization();
        }
    }

    for (auto& [_, p] : peers_) {
        if (p->State() == PeerState::Active) {
            p->InitBitfield(meta_->PieceCount());
            if (p->deferred_have_all) {
                p->SetPeerHasAll();
                p->deferred_have_all = false;
            } else if (p->deferred_have_none) {
                p->SetPeerHasNone();
                p->deferred_have_none = false;
            } else if (p->deferred_bitfield.has_value() &&
                       ValidateBitfield(*p->deferred_bitfield, meta_->PieceCount())) {
                p->SetBitfield(*p->deferred_bitfield);
                p->deferred_bitfield.reset();
            }
            std::erase_if(p->peer_allowed_fast,
                          [&](std::uint32_t idx) { return idx >= meta_->PieceCount(); });
            std::erase_if(p->peer_suggested_pieces,
                          [&](std::uint32_t idx) { return idx >= meta_->PieceCount(); });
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
            if (state_ != TorrentState::Checking) {
                UpdateInterest(*p);
                FillPipeline(*p);
                FlushAndUpdatePeer(*p);
            }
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
        const auto fpieces = static_cast<std::uint32_t>((f.length + meta_->piece_length - 1ULL) /
                                                        meta_->piece_length);
        pending_layer_reqs_.push_back(PendingPieceLayerReq{.pieces_root = *f.pieces_root,
                                                           .piece_count = fpieces,
                                                           .next_index = 0,
                                                           .collected = {},
                                                           .in_flight = false,
                                                           .peer_id = 0,
                                                           .sent_at = {}});
    }
}

void TorrentSession::Pause() {
    user_paused_ = true;
    resume_after_check_ = false;
    if (state_ == TorrentState::Paused) {
        return;
    }
    state_ = TorrentState::Paused;
    ShutdownAllPeers();
    disk_->AsyncFlushTorrent(id_);
}

void TorrentSession::Resume() {
    user_paused_ = false;
    if (state_ == TorrentState::Checking && download_completion_pending_) {
        resume_after_move_ = true;
        resume_after_check_ = true;
    }
    if (state_ != TorrentState::Paused && state_ != TorrentState::Queued) {
        return;
    }
    if (!meta_.has_value()) {
        state_ = TorrentState::FetchingMetadata;
    } else if (picker_ && picker_->IsComplete()) {
        EnterSeeding();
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
            EnterSeeding();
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

void TorrentSession::RemoveTag(const std::string& tag) { std::erase(tags_, tag); }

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
    SyncTrackersFromTiers();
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
        const bool dup =
            std::ranges::any_of(web_seeds_, [&](const WebSeedEntry& e) { return e.url == u; });
        if (dup) {
            continue;
        }
        web_seeds_.push_back(
            WebSeedEntry{.url = std::move(u), .virtual_peer_id = 0x8000000000000000ULL + idx++});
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
    candidate_cooldowns_.insert_or_assign(ep, std::chrono::steady_clock::now() +
                                                  std::chrono::seconds(60));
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
            EnterSeeding();
        }
    }
}

void TorrentSession::SetSequential(bool sequential) {
    sequential_ = sequential;
    if (picker_) {
        picker_->SetSequential(sequential);
    }
}

void TorrentSession::SetFirstLastPiecePriority(bool enabled) {
    first_last_piece_priority_ = enabled;
    if (picker_) {
        picker_->SetFirstLastPiecePriority(enabled);
    }
}

void TorrentSession::SetSuperSeeding(bool enabled) {
    if (super_seeding_ == enabled) {
        return;
    }
    super_seeding_ = enabled;
    if (enabled) {
        if (state_ == TorrentState::Seeding && meta_.has_value()) {
            EnsureSuperSeederInitialized();
            std::vector<std::uint64_t> ids;
            ids.reserve(peers_.size());
            for (const auto& [pid, _] : peers_) {
                ids.push_back(pid);
            }
            for (std::uint64_t pid : ids) {
                if (auto it = peers_.find(pid); it != peers_.end()) {
                    MaybeOfferSuperSeedPiece(*it->second);
                }
            }
        }
    } else {
        std::vector<std::uint64_t> deferred_ids(super_seeding_peers_.begin(),
                                                super_seeding_peers_.end());
        super_seeding_peers_.clear();
        super_seeder_.reset();
        for (std::uint64_t pid : deferred_ids) {
            if (auto it = peers_.find(pid);
                it != peers_.end() && it->second->State() == PeerState::Active) {
                SendBitfield(*it->second);
                FlushAndUpdatePeer(*it->second);
            }
        }
    }
}

void TorrentSession::RenameDisplay(std::string new_name) {
    if (!new_name.empty()) {
        display_name_ = std::move(new_name);
    }
}

void TorrentSession::RenameFile(std::size_t file_index, std::filesystem::path new_relative_path) {
    if (!meta_.has_value() || file_index >= meta_->files.size() ||
        meta_->files[file_index].is_pad) {
        return;
    }
    auto safe = ValidateSafeRelativePath(new_relative_path.generic_string());
    if (!safe) {
        error_message_ = safe.error().message;
        return;
    }
    disk_->AsyncRenameFile(id_, file_index, std::move(*safe));
}

Result<std::vector<std::byte>> TorrentSession::ExportTorrentBytes() const {
    if (!meta_.has_value()) {
        return MakeError(ErrorCode::InvalidArgument, "Torrent metadata is not yet resolved");
    }
    TorrentMeta copy = *meta_;
    copy.tracker_tiers = tracker_tiers_;
    copy.web_seeds.clear();
    for (const auto& ws : web_seeds_) {
        if (!ws.url.empty()) {
            copy.web_seeds.push_back(ws.url);
        }
    }
    return harbour::ExportTorrentBytes(copy);
}

void TorrentSession::ForceRecheck() {
    if (!meta_.has_value() || state_ == TorrentState::Checking || download_completion_pending_) {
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
    if (!download_completion_pending_) {
        (void)StartStorageMove(std::move(new_save_path));
    }
}

bool TorrentSession::StartStorageMove(std::filesystem::path new_save_path) {
    if (new_save_path.empty() || state_ == TorrentState::Checking) {
        return false;
    }
    std::error_code eq_ec;
    if (new_save_path == save_path_ ||
        (std::filesystem::exists(save_path_, eq_ec) &&
         std::filesystem::exists(new_save_path, eq_ec) &&
         std::filesystem::equivalent(save_path_, new_save_path, eq_ec))) {
        return false;
    }
    if (!meta_.has_value()) {
        save_path_ = std::move(new_save_path);
        return false;
    }
    resume_after_move_ = (state_ != TorrentState::Paused);
    ShutdownAllPeers();
    error_message_.clear();
    state_ = TorrentState::Checking;
    disk_->AsyncMoveTorrent(id_, std::move(new_save_path));
    return true;
}

void TorrentSession::OnTick(std::chrono::steady_clock::time_point now, std::uint16_t listen_port,
                            RateLimiter& global_dl_limiter, RateLimiter& global_ul_limiter,
                            std::size_t* global_half_open_budget) {
    global_dl_limiter_ = &global_dl_limiter;
    global_ul_limiter_ = &global_ul_limiter;
    dl_limiter_.Refill(now);
    ul_limiter_.Refill(now);

    if (completion_announce_pending_) {
        completion_announce_pending_ = false;
        if (!announced_completed_) {
            announced_completed_ = true;
            RequestTrackerAnnounce(TrackerEvent::Completed, listen_port);
        }
    }

    if (state_ == TorrentState::Paused || state_ == TorrentState::Queued ||
        state_ == TorrentState::Error ||
        (download_completion_pending_ && ShouldPauseOnComplete())) {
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

    std::vector<std::uint64_t> timed_out_peers;
    bool any_block_cancelled = false;
    for (auto& [pid, peer] : peers_) {
        const auto idle = now - peer->last_rx_time;
        if (peer->State() == PeerState::MseHandshaking && idle >= std::chrono::seconds(2)) {
            timed_out_peers.push_back(pid);
            continue;
        }
        if ((peer->State() == PeerState::Connecting || peer->State() == PeerState::Handshaking) &&
            idle >= std::chrono::seconds(6)) {
            timed_out_peers.push_back(pid);
            continue;
        }
        if (peer->State() == PeerState::Active && idle >= std::chrono::seconds(120)) {
            timed_out_peers.push_back(pid);
            continue;
        }
        if (picker_ && !peer->outbound_requests.empty()) {
            bool peer_had_timeout = false;
            std::erase_if(peer->outbound_requests, [&](const PeerConnection::OutboundRequest& req) {
                if (now - req.sent_at >= std::chrono::seconds(20)) {
                    peer->QueueMessage(
                        WireCancel{req.block.piece, req.block.offset, req.block.length});
                    picker_->CancelBlockRequest(req.block, pid);
                    peer_had_timeout = true;
                    any_block_cancelled = true;
                    return true;
                }
                return false;
            });
            if (peer_had_timeout) {
                peer->snubbed = true;
            }
        }
        if (peer->NativeHandle() != kInvalidSocket) {
            (void)poller_->Update(peer->NativeHandle(), peer->DesiredPollEvents());
        }
    }
    for (std::uint64_t pid : timed_out_peers) {
        RemovePeer(pid);
    }
    if (any_block_cancelled) {
        for (auto& [_, peer] : peers_) {
            if (peer->State() == PeerState::Active) {
                FillPipeline(*peer);
                FlushAndUpdatePeer(*peer);
            }
        }
    }
    if (state_ == TorrentState::FetchingMetadata && metadata_fetcher_ &&
        metadata_fetcher_->HasSize()) {
        metadata_fetcher_->ExpireStaleRequests(now, std::chrono::seconds(10));
        for (auto& [_, peer] : peers_) {
            if (peer->State() == PeerState::Active && peer->peer_ut_metadata_id.has_value()) {
                const auto reqs = metadata_fetcher_->PickRequests(peer->Id(), 4U, now);
                for (std::uint32_t idx : reqs) {
                    peer->QueueMessage(
                        WireExtended{*peer->peer_ut_metadata_id, EncodeMetadataRequest(idx)});
                }
                if (!reqs.empty()) {
                    FlushAndUpdatePeer(*peer);
                }
            }
        }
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
    for (auto& [_, peer] : peers_) {
        if (peer && peer->State() == PeerState::Active && peer->seed_close_at.has_value() &&
            now >= *peer->seed_close_at) {
            peer->SetState(PeerState::Closing);
        }
    }

    if (state_ != TorrentState::Checking) {
        if (!announced_started_) {
            announced_started_ = true;
            RequestTrackerAnnounce(TrackerEvent::Started, listen_port);
            next_announce_ = now + std::chrono::seconds(announce_interval_sec_);
        } else if (state_ == TorrentState::Seeding && !announced_completed_) {
            announced_completed_ = true;
            RequestTrackerAnnounce(TrackerEvent::Completed, listen_port);
            next_announce_ = now + std::chrono::seconds(announce_interval_sec_);
        } else if (IsPrivate()) {
            if (now >= next_announce_) {
                RequestTrackerAnnounce(TrackerEvent::None, listen_port);
                next_announce_ = now + std::chrono::seconds(announce_interval_sec_);
            }
        } else {
            PumpPerTrackerAnnounces(now, listen_port);
        }
    }

    StartOutgoingConnections(global_half_open_budget);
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
                snaps.push_back(ChokerPeerSnapshot{.id = pid,
                                                   .peer_interested = p->peer_interested,
                                                   .currently_choked = p->am_choking,
                                                   .snubbed = p->snubbed,
                                                   .download_bps = p->DownloadRateBps(),
                                                   .upload_bps = p->UploadRateBps()});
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
                if (it->second->peer_supports_fast) {
                    const auto& allow = it->second->local_allowed_fast;
                    for (const auto& blk : it->second->incoming_requests) {
                        if (std::ranges::find(allow, blk.piece) == allow.end()) {
                            it->second->QueueMessage(
                                WireRejectRequest{blk.piece, blk.offset, blk.length});
                        }
                    }
                    std::erase_if(it->second->incoming_requests, [&](const BlockId& blk) {
                        return std::ranges::find(allow, blk.piece) == allow.end();
                    });
                }
                FlushAndUpdatePeer(*it->second);
            }
        }
        next_choke_ = now + std::chrono::seconds(10);
    }

    if (state_ == TorrentState::Seeding) {
        if (super_seeding_) {
            EnsureSuperSeederInitialized();
            std::vector<std::uint64_t> offer_ids;
            offer_ids.reserve(peers_.size());
            for (const auto& [pid, _] : peers_) {
                offer_ids.push_back(pid);
            }
            for (std::uint64_t pid : offer_ids) {
                if (auto it = peers_.find(pid); it != peers_.end()) {
                    MaybeOfferSuperSeedPiece(*it->second);
                }
            }
        }
        const double eff_ratio =
            seed_ratio_override_ >= 0.0 ? seed_ratio_override_ : settings_->seed_ratio_limit;
        const std::uint64_t eff_time_min =
            seed_time_override_minutes_ >= 0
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
        if (limit_reached && !download_completion_pending_) {
            seed_limit_remove_requested_ =
                settings_->seed_limit_action == SeedLimitAction::RemoveTorrent;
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
        const auto last_p =
            static_cast<std::uint32_t>((f.offset + f.length - 1ULL) / meta_->piece_length);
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

bool TorrentSession::ShouldPauseOnComplete() const noexcept {
    return completion_mode_override_ == CompletionModeOverride::Pause ||
           (completion_mode_override_ == CompletionModeOverride::Global &&
            settings_->pause_on_complete);
}

bool TorrentSession::ConsumeSeedLimitRemoveRequested() noexcept {
    return std::exchange(seed_limit_remove_requested_, false);
}

void TorrentSession::EmitCompletionNotice() {
    if (!download_completion_pending_) {
        return;
    }
    download_completion_pending_ = false;
    if (completion_notified_) {
        return;
    }
    completion_notified_ = true;
    if (completed_unix_time_ == 0) {
        completed_unix_time_ = static_cast<std::int64_t>(std::time(nullptr));
    }
    if (ShouldPauseOnComplete()) {
        completion_announce_pending_ = true;
        Pause();
    }
    if (!on_completed_) {
        return;
    }
    std::filesystem::path content = save_path_;
    if (meta_.has_value() && !meta_->name.empty()) {
        content /= meta_->name;
    }
    on_completed_(CompletionNotice{.torrent_id = id_,
                                   .name = display_name_,
                                   .content_path = content.string(),
                                   .save_path = save_path_.string(),
                                   .info_hash_hex = ToHex(info_hash_),
                                   .category = category_,
                                   .tags = tags_});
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
    res.first_last_piece_priority = first_last_piece_priority_;
    res.super_seeding = super_seeding_;
    res.auto_tmm = auto_tmm_;
    res.file_path_overrides = file_path_overrides_;
    res.category = category_;
    res.tags = tags_;
    res.queue_position = queue_position_;
    res.added_unix_time = added_unix_time_;
    res.completed_unix_time = completed_unix_time_;
    res.seeding_seconds = seeding_seconds_;
    res.download_limit_bps = dl_limiter_.LimitBytesPerSec();
    res.upload_limit_bps = ul_limiter_.LimitBytesPerSec();
    res.seed_ratio_override = seed_ratio_override_;
    res.seed_time_override_minutes = seed_time_override_minutes_;
    res.completion_mode_override = static_cast<std::uint8_t>(completion_mode_override_);
    res.completion_pending = download_completion_pending_;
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
    const std::vector<MagnetFileRange> select_only =
        meta_.has_value() ? ComputeMagnetSelectOnlyRanges(*meta_, file_priorities_)
                          : magnet_select_only_;
    snap.magnet_uri =
        FormatMagnetUri(info_hash_v1_, info_hash_v2_, display_name_, flat_trackers, select_only);
    snap.name = display_name_;
    snap.save_path = save_path_.string();
    snap.state = state_;
    snap.error_message = error_message_;
    snap.uploaded_bytes = uploaded_bytes_;
    snap.downloaded_bytes = downloaded_bytes_;
    snap.wasted_bytes = wasted_bytes_;
    snap.hashfail_bytes = hashfail_bytes_;
    snap.hashfail_count = hashfail_count_;
    snap.download_bps = total_dl_bps_;
    snap.upload_bps = total_ul_bps_;
    snap.download_limit_bps = dl_limiter_.LimitBytesPerSec();
    snap.upload_limit_bps = ul_limiter_.LimitBytesPerSec();
    snap.seed_ratio_override = seed_ratio_override_;
    snap.seed_time_override_minutes = seed_time_override_minutes_;
    snap.completion_mode_override = completion_mode_override_;
    snap.sequential = sequential_;
    snap.first_last_piece_priority = first_last_piece_priority_;
    snap.super_seeding = super_seeding_;
    snap.auto_tmm = auto_tmm_;
    snap.category = category_;
    snap.tags = tags_;
    snap.queue_position = queue_position_;
    snap.added_unix_time = added_unix_time_;
    snap.completed_unix_time = completed_unix_time_;
    snap.seeding_seconds = seeding_seconds_;
    snap.trackers = tracker_statuses_;
    for (const auto& tr : tracker_statuses_) {
        if (tr.has_scrape || tr.status == "Working") {
            snap.has_swarm_counts = true;
            snap.total_seeders = std::max(snap.total_seeders, tr.seeders);
            snap.total_leechers = std::max(snap.total_leechers, tr.leechers);
        }
    }
    if (!snap.has_swarm_counts && has_dht_scrape_) {
        snap.has_swarm_counts = true;
        snap.total_seeders = dht_seeders_;
        snap.total_leechers = dht_leechers_;
    }
    for (const auto& ws : web_seeds_) {
        snap.web_seeds.push_back(WebSeedSnapshot{.url = ws.url,
                                                 .status = ws.status,
                                                 .download_bps = ws.download_bps,
                                                 .downloaded_bytes = ws.downloaded_bytes});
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
            std::uint64_t min_copies = 0;
            std::uint32_t rarest_count = 0;
            const PieceMapper mapper(*meta_);
            for (std::uint32_t p = 0; p < snap.piece_count; ++p) {
                const std::uint64_t copies =
                    snap.piece_availability[p] + (snap.have_pieces[p] ? 1ULL : 0ULL);
                if (p == 0 || copies < min_copies) {
                    min_copies = copies;
                    rarest_count = 1;
                } else if (copies == min_copies) {
                    ++rarest_count;
                }
                if (mapper.IsPieceWanted(p, file_priorities_)) {
                    const std::uint32_t ps = meta_->PieceSize(p);
                    wanted += ps;
                    if (snap.have_pieces[p]) {
                        verified += ps;
                    }
                }
            }
            if (snap.piece_count > 0) {
                snap.availability =
                    static_cast<double>(min_copies) +
                    static_cast<double>(snap.piece_count - rarest_count) / snap.piece_count;
            }
            snap.wanted_bytes = wanted;
            snap.verified_bytes = verified;
            snap.progress =
                wanted == 0ULL ? 1.0 : static_cast<double>(verified) / static_cast<double>(wanted);
            if (total_dl_bps_ > 1.0 && verified < wanted) {
                snap.eta_seconds = static_cast<std::int64_t>(
                    static_cast<double>(wanted - verified) / total_dl_bps_);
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
                const auto last_p =
                    static_cast<std::uint32_t>((f.offset + f.length - 1ULL) / meta_->piece_length);
                for (std::uint32_t p = first_p; p <= last_p; ++p) {
                    if (p < snap.have_pieces.size() && snap.have_pieces[p]) {
                        const std::uint64_t ps =
                            static_cast<std::uint64_t>(p) * meta_->piece_length;
                        const std::uint64_t pe = ps + meta_->PieceSize(p);
                        const std::uint64_t ov_s = std::max(ps, f.offset);
                        const std::uint64_t ov_e = std::min(pe, f.offset + f.length);
                        if (ov_e > ov_s) {
                            comp += (ov_e - ov_s);
                        }
                    }
                }
            }
            snap.files.push_back(FileSnapshot{.relative_path = f.relative_path.generic_string(),
                                              .length = f.length,
                                              .completed_bytes = comp,
                                              .priority = prio});
        }
    }

    for (const auto& [_, p] : peers_) {
        if (p->State() != PeerState::Active && p->State() != PeerState::Handshaking) {
            continue;
        }
        ++snap.connected_peers;
        const std::size_t p_total = p->PeerPieces().size();
        const double p_prog =
            p_total == 0U ? 0.0
                          : static_cast<double>(p->PeerHaveCount()) / static_cast<double>(p_total);
        if (p_total > 0U && p->PeerHaveCount() == p_total) {
            ++snap.connected_seeds;
        }
        snap.peers.push_back(PeerSnapshot{.address = p->RemoteEndpoint().ToString(),
                                          .client = p->ClientName(),
                                          .download_bps = p->DownloadRateBps(),
                                          .upload_bps = p->UploadRateBps(),
                                          .progress = p_prog,
                                          .encrypted = p->IsEncrypted(),
                                          .is_ipv6 = p->RemoteEndpoint().ip.IsV6(),
                                          .transport = p->Transport(),
                                          .choked_by_peer = p->peer_choking,
                                          .choking_peer = p->am_choking,
                                          .am_interested = p->am_interested,
                                          .peer_interested = p->peer_interested,
                                          .incoming = p->IsIncoming(),
                                          .snubbed = p->snubbed,
                                          .supports_v2 = p->peer_supports_v2,
                                          .supports_holepunch = p->peer_ut_holepunch_id.has_value(),
                                          .upload_only = p->peer_upload_only});
    }

    return snap;
}

} // namespace harbour
