#include "session/torrent_session.hpp"

#include <algorithm>
#include <filesystem>

#include "crypto/merkle_tree.hpp"

namespace harbour {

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

void TorrentSession::BeginDownloadFinalization() {
    download_completion_pending_ = true;
    completion_flush_pending_ = true;
    if (ShouldPauseOnComplete()) {
        ShutdownAllPeers();
    }
    disk_->AsyncFlushTorrent(id_);
}

void TorrentSession::OnDiskCompletion(const DiskCompletion& comp) {
    if (const auto* wr = std::get_if<DiskWriteResult>(&comp)) {
        if (wr->error.has_value()) {
            HandleStorageFailure(*wr->error);
        }
        return;
    }
    if (const auto* flr = std::get_if<DiskFlushResult>(&comp)) {
        if (flr->error.has_value()) {
            completion_flush_pending_ = false;
            download_completion_pending_ = false;
            HandleStorageFailure(*flr->error);
        } else if (completion_flush_pending_) {
            completion_flush_pending_ = false;
            if (!picker_ || !picker_->IsComplete()) {
                download_completion_pending_ = false;
                return;
            }
            if (uses_incomplete_ext_) {
                pending_finalize_ = true;
                disk_->AsyncFinalizeTorrent(id_);
            } else if (!StartStorageMove(final_save_path_)) {
                EmitCompletionNotice();
            }
        }
        return;
    }
    if (const auto* vr = std::get_if<DiskVerifyResult>(&comp)) {
        if (!picker_)
            return;
        if (vr->error.has_value()) {
            HandleStorageFailure(*vr->error);
            return;
        }
        if (vr->passed) {
            const bool was_complete = picker_->IsComplete();
            picker_->MarkPieceVerified(vr->piece);
            BroadcastHave(vr->piece);
            if (uses_incomplete_ext_) {
                FinalizeCompletedFilesForPiece(vr->piece);
            }
            if (!was_complete && picker_->IsComplete() &&
                (state_ == TorrentState::Downloading || state_ == TorrentState::Paused ||
                 state_ == TorrentState::Queued)) {
                if (state_ == TorrentState::Downloading) {
                    EnterSeeding();
                }
                BeginDownloadFinalization();
            }
        } else {
            const std::uint64_t hf_bytes = meta_.has_value() ? meta_->PieceSize(vr->piece) : 0ULL;
            hashfail_bytes_ += hf_bytes;
            ++hashfail_count_;
            if (on_traffic_) {
                on_traffic_(0ULL, 0ULL, 0ULL, hf_bytes, 1ULL);
            }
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
                               pl_it != meta_->piece_layers.end() &&
                               local_piece < pl_it->second.size()) {
                        expected_piece_root = pl_it->second[local_piece];
                    }
                    if (expected_piece_root.has_value()) {
                        for (auto& [pid, p] : peers_) {
                            if (p->State() == PeerState::Active && p->peer_supports_v2 &&
                                p->PeerHasPiece(vr->piece)) {
                                const std::uint32_t blocks_per_piece =
                                    std::max(1U, meta_->piece_length / kMerkleBlockSize);
                                const std::uint32_t req_len = NextPow2U32(
                                    static_cast<std::uint32_t>(vr->block_hashes.size()));
                                p->QueueMessage(WireHashRequest{*file.pieces_root, 0U,
                                                                local_piece * blocks_per_piece,
                                                                req_len, 0U});
                                FlushAndUpdatePeer(*p);
                                pending_block_recovery_.emplace(
                                    vr->piece,
                                    PendingBlockRecovery{
                                        .piece = vr->piece,
                                        .pieces_root = *file.pieces_root,
                                        .expected_piece_root = *expected_piece_root,
                                        .pad_to_piece_length = (file.length > meta_->piece_length),
                                        .local_block_hashes = vr->block_hashes,
                                        .peer_id = pid,
                                        .sent_at = std::chrono::steady_clock::now()});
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
                for (const auto& [pid, _] : peers_)
                    ids.push_back(pid);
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
            pit->second->QueueMessage(
                WireHashReject{req.pieces_root, 0U, req.index, req.length, req.proof_layers});
            FlushAndUpdatePeer(*pit->second);
            return;
        }
        auto hashes = *bhr->block_hashes;
        const std::uint32_t span = NextPow2U32(static_cast<std::uint32_t>(hashes.size()));
        while (hashes.size() < span) {
            hashes.push_back(MerkleZeroHash(0U));
        }
        pit->second->QueueMessage(WireHashes{req.pieces_root, 0U, req.index, req.length,
                                             req.proof_layers, std::move(hashes)});
        FlushAndUpdatePeer(*pit->second);
        return;
    }

    if (const auto* rr = std::get_if<DiskReadResult>(&comp)) {
        if (!rr->data.has_value()) {
            return;
        }
        const auto pit = peers_.find(rr->request_tag);
        if (pit == peers_.end() || pit->second->State() != PeerState::Active) {
            return;
        }
        const bool allowed_fast = pit->second->peer_supports_fast &&
                                  std::ranges::find(pit->second->local_allowed_fast, rr->piece) !=
                                      pit->second->local_allowed_fast.end();
        if (pit->second->am_choking && !allowed_fast) {
            return;
        }
        const std::size_t n = rr->data->size();
        pit->second->RecordUploadBytes(n);
        uploaded_bytes_ += n;
        if (on_traffic_) {
            on_traffic_(0ULL, n, 0ULL, 0ULL, 0ULL);
        }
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
        picker_ = std::make_unique<PiecePicker>(*meta_, *cr->have_pieces, file_priorities_,
                                                sequential_, first_last_piece_priority_);
        const bool finish_after_check = download_completion_pending_ && picker_->IsComplete();
        download_completion_pending_ = false;
        if (!resume_after_check_ || user_paused_) {
            state_ = TorrentState::Paused;
            announced_completed_ = picker_->IsComplete();
            if (finish_after_check) {
                BeginDownloadFinalization();
            }
            return;
        }
        announced_completed_ = picker_->IsComplete();
        if (announced_completed_) {
            EnterSeeding();
        } else {
            state_ = TorrentState::Downloading;
        }
        if (finish_after_check) {
            BeginDownloadFinalization();
        }
        std::vector<std::uint64_t> ids;
        for (const auto& [pid, _] : peers_)
            ids.push_back(pid);
        for (std::uint64_t pid : ids) {
            if (auto it = peers_.find(pid);
                it != peers_.end() && it->second->State() == PeerState::Active) {
                if (it->second->PeerHaveCount() > 0U) {
                    picker_->AddPeerBitfield(it->second->PeerPieces());
                }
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
            download_completion_pending_ = false;
            pending_finalize_ = false;
            state_ = TorrentState::Error;
            error_message_ = fr->error->message;
            return;
        }
        if (pending_finalize_) {
            pending_finalize_ = false;
            uses_incomplete_ext_ = false;
            if (!picker_ || !picker_->IsComplete()) {
                download_completion_pending_ = false;
                return;
            }
            if (!StartStorageMove(final_save_path_)) {
                EmitCompletionNotice();
            }
        }
        return;
    }

    if (const auto* mr = std::get_if<DiskMoveResult>(&comp)) {
        if (mr->error.has_value()) {
            download_completion_pending_ = false;
            state_ = TorrentState::Error;
            error_message_ = mr->error->message;
            return;
        }
        save_path_ = mr->new_save_path;
        if (!final_save_path_.empty() && save_path_ == final_save_path_) {
            final_save_path_.clear();
        }
        if (!picker_ || !picker_->IsComplete()) {
            download_completion_pending_ = false;
        }
        if (!resume_after_move_ || user_paused_) {
            state_ = TorrentState::Paused;
            EmitCompletionNotice();
        } else if (picker_ && picker_->IsComplete()) {
            EnterSeeding();
            EmitCompletionNotice();
        } else {
            state_ = TorrentState::Downloading;
            next_announce_ = std::chrono::steady_clock::now();
        }
        return;
    }

    if (const auto* rfr = std::get_if<DiskRenameFileResult>(&comp)) {
        if (rfr->error.has_value()) {
            error_message_ = rfr->error->message;
            return;
        }
        if (meta_.has_value() && rfr->file_index < meta_->files.size()) {
            meta_->files[rfr->file_index].relative_path = rfr->new_relative_path;
            file_path_overrides_[rfr->file_index] = rfr->new_relative_path.generic_string();
        }
    }
}

void TorrentSession::SyncTrackersFromTiers() {
    tracker_statuses_.clear();
    const auto now = std::chrono::steady_clock::now();
    std::unordered_map<std::string, TrackerRuntimeState> next_runtime;
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            tracker_statuses_.push_back(TrackerSnapshot{url, "Pending", 0U, 0U});
            if (auto it = tracker_runtime_.find(url); it != tracker_runtime_.end()) {
                next_runtime.insert_or_assign(url, it->second);
            } else {
                next_runtime.insert_or_assign(url, TrackerRuntimeState{.next_announce = now});
            }
        }
    }
    tracker_runtime_ = std::move(next_runtime);
    trackers_->RegisterTorrent(id_, tracker_tiers_, IsPrivate());
}

void TorrentSession::OnTrackerResult(const TrackerAnnounceResult& res) {
    const auto now = std::chrono::steady_clock::now();
    auto rt_it = tracker_runtime_.find(res.tracker_url);
    if (res.response.has_value()) {
        const std::uint32_t interval = std::max<std::uint32_t>(15U, res.response->interval_sec);
        announce_interval_sec_ = std::min(announce_interval_sec_, interval);
        next_announce_ = now + std::chrono::seconds(announce_interval_sec_);
        AddCandidatePeers(res.response->peers);
        if (rt_it != tracker_runtime_.end()) {
            rt_it->second.in_flight = false;
            rt_it->second.failure_count = 0U;
            rt_it->second.interval_sec = interval;
            rt_it->second.next_announce = now + std::chrono::seconds(interval);
        }
        for (auto& ts : tracker_statuses_) {
            if (ts.url == res.tracker_url) {
                ts.status = "Working";
                ts.seeders = res.response->seeders;
                ts.leechers = res.response->leechers;
                break;
            }
        }
    } else if (res.response.error().code == ErrorCode::Unsupported) {
        if (rt_it != tracker_runtime_.end()) {
            rt_it->second.in_flight = false;
            rt_it->second.next_announce = now + std::chrono::seconds(300U);
        }
        for (auto& ts : tracker_statuses_) {
            if (ts.url == res.tracker_url) {
                ts.status = res.response.error().message;
                break;
            }
        }
    } else {
        std::uint32_t backoff_sec = 30U;
        if (rt_it != tracker_runtime_.end()) {
            rt_it->second.in_flight = false;
            ++rt_it->second.failure_count;
            const std::uint32_t shift =
                std::min<std::uint32_t>(rt_it->second.failure_count - 1U, 4U);
            backoff_sec = std::min<std::uint32_t>(300U, 30U << shift);
            rt_it->second.next_announce = now + std::chrono::seconds(backoff_sec);
        }
        next_announce_ = std::min(next_announce_, now + std::chrono::seconds(backoff_sec));
        for (auto& ts : tracker_statuses_) {
            if (ts.url == res.tracker_url) {
                ts.status = res.response.error().message;
                break;
            }
        }
    }
}

void TorrentSession::RequestTrackerScrape() {
    if (bind_cfg_.IsBlocked() || trackers_ == nullptr || tracker_tiers_.empty()) {
        return;
    }
    next_scrape_ = std::chrono::steady_clock::now() + std::chrono::minutes(15);
    trackers_->RequestScrape(id_, info_hash_);
}

void TorrentSession::MaybeAutoScrape(std::chrono::steady_clock::time_point now) {
    if (now >= next_scrape_) {
        RequestTrackerScrape();
    }
}

void TorrentSession::OnTrackerScrape(const TrackerScrapeResult& res) {
    if (!res.stats.has_value()) {
        if (res.stats.error().code == ErrorCode::Unsupported) {
            for (auto& ts : tracker_statuses_) {
                if (ts.url == res.tracker_url && (ts.status.empty() || ts.status == "Pending")) {
                    ts.status = res.stats.error().message;
                    break;
                }
            }
        }
        return;
    }
    for (auto& ts : tracker_statuses_) {
        if (ts.url == res.tracker_url) {
            ts.seeders = res.stats->seeders;
            ts.leechers = res.stats->leechers;
            ts.completed = res.stats->completed;
            ts.has_scrape = true;
            if (ts.status.empty() || ts.status == "Pending") {
                ts.status = "Scraped";
            }
            break;
        }
    }
}

void TorrentSession::OnDhtScrape(std::uint32_t seeders, std::uint32_t leechers) noexcept {
    dht_seeders_ = std::max(dht_seeders_, seeders);
    dht_leechers_ = std::max(dht_leechers_, leechers);
    has_dht_scrape_ = true;
}

void TorrentSession::PumpPerTrackerAnnounces(std::chrono::steady_clock::time_point now,
                                             std::uint16_t listen_port) {
    if (bind_cfg_.IsBlocked() || tracker_tiers_.empty()) {
        return;
    }
    TrackerAnnounceRequest req{};
    req.info_hash = info_hash_;
    req.peer_id = local_peer_id_;
    req.port = listen_port;
    req.uploaded = uploaded_bytes_;
    req.downloaded = downloaded_bytes_;
    req.left = ComputeLeftBytes();
    req.event = TrackerEvent::None;
    req.numwant = 50U;

    const auto sec = SecondarySwarmHash();
    for (auto& ts : tracker_statuses_) {
        auto rt_it = tracker_runtime_.find(ts.url);
        if (rt_it == tracker_runtime_.end() || rt_it->second.in_flight ||
            now < rt_it->second.next_announce) {
            continue;
        }
        rt_it->second.in_flight = true;
        rt_it->second.next_announce = now + std::chrono::seconds(30);
        ts.status = "Updating...";
        trackers_->RequestAnnounceUrl(id_, ts.url, req);
        if (sec.has_value()) {
            TrackerAnnounceRequest sec_req = req;
            sec_req.info_hash = *sec;
            trackers_->RequestAnnounceUrl(id_, ts.url, sec_req);
        }
    }
}

void TorrentSession::RequestTrackerAnnounce(TrackerEvent event, std::uint16_t listen_port) {
    if (bind_cfg_.IsBlocked() || tracker_tiers_.empty()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    for (auto& ts : tracker_statuses_) {
        if (!IsPrivate() || ts.status == "Pending") {
            ts.status = "Updating...";
        }
        if (auto rt_it = tracker_runtime_.find(ts.url); rt_it != tracker_runtime_.end()) {
            rt_it->second.in_flight = !IsPrivate();
            rt_it->second.next_announce = now + std::chrono::seconds(30);
        }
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
    if (bind_cfg_.IsBlocked() || web_seed_manager_ == nullptr || !meta_.has_value() || !picker_ ||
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
        it->retry_after = std::chrono::steady_clock::now() + std::chrono::seconds(2U << shift);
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
        std::vector<std::byte> block_vec(bytes.begin() + static_cast<std::ptrdiff_t>(off),
                                         bytes.begin() + static_cast<std::ptrdiff_t>(off + len));
        disk_->AsyncWriteBlock(id_, res.piece, off, std::move(block_vec));
        if (picker_->MarkBlockReceived(res.piece, off)) {
            ready_verify = true;
        }
    }
    if (ready_verify) {
        disk_->AsyncVerifyPiece(id_, res.piece);
    }
}

} // namespace harbour
