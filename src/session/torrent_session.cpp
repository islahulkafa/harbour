#include "session/torrent_session.hpp"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <ranges>

#include "peer/tcp_transport.hpp"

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

    meta_ = std::move(meta);
    metadata_fetcher_.reset();
    picker_ = std::make_unique<PiecePicker>(*meta_, initial_have, file_priorities_, sequential_);
    (void)disk_->RegisterTorrent(id_, *meta_, save_path_, file_priorities_);

    if (resume.has_value() && resume->paused) {
        state_ = TorrentState::Paused;
    } else if (have_valid_resume) {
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
            UpdateInterest(*p);
            FillPipeline(*p);
        }
    }
}

void TorrentSession::Pause() {
    if (state_ == TorrentState::Paused) {
        return;
    }
    state_ = TorrentState::Paused;
    ShutdownAllPeers();
    disk_->AsyncFlushTorrent(id_);
}

void TorrentSession::Resume() {
    if (state_ != TorrentState::Paused) {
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
        if (known_candidates_.insert(ep).second) {
            candidate_peers_.push_back(ep);
        }
    }
}

void TorrentSession::AttachInboundPeer(std::unique_ptr<PeerConnection> peer) {
    if (state_ == TorrentState::Paused ||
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
    (void)poller_->Add(h, peer->DesiredPollEvents());
    handle_to_peer_.insert_or_assign(h, pid);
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
        (void)poller_->Update(h, ptr->DesiredPollEvents());
    }
}

bool TorrentSession::OwnsSocket(NativeSocketHandle handle) const noexcept {
    return handle_to_peer_.contains(handle);
}

void TorrentSession::StartOutgoingConnections() {
    if (state_ == TorrentState::Paused || state_ == TorrentState::Checking ||
        state_ == TorrentState::Error) {
        return;
    }
    while (!candidate_peers_.empty() && peers_.size() < settings_->max_connections_per_torrent) {
        const Endpoint ep = candidate_peers_.front();
        candidate_peers_.pop_front();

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

        auto transport = TcpTransport::ConnectNonBlocking(ep);
        if (!transport) {
            continue;
        }
        const std::uint64_t pid = next_peer_id_++;
        auto peer = std::make_unique<PeerConnection>(
            pid,
            std::make_unique<TcpTransport>(std::move(*transport)),
            false
        );
        if (meta_.has_value()) {
            peer->InitBitfield(meta_->PieceCount());
        }
        const NativeSocketHandle h = peer->NativeHandle();
        (void)poller_->Add(h, peer->DesiredPollEvents());
        handle_to_peer_.insert_or_assign(h, pid);
        peers_.insert_or_assign(pid, std::move(peer));
    }
}

void TorrentSession::SendHandshake(PeerConnection& peer, std::uint16_t /*listen_port*/) {
    if (peer.HandshakeSent()) {
        return;
    }
    PeerHandshake hs{};
    hs.SetSupportsExtensions(true);
    hs.SetSupportsDht(!IsPrivate() && settings_->enable_dht);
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
        (peer.State() == PeerState::Connecting && HasEvent(events, PollEvents::HangUp))) {
        RemovePeer(pid);
        return;
    }

    if (HasEvent(events, PollEvents::Write) || peer.State() == PeerState::Connecting) {
        const auto prev_state = peer.State();
        auto flushed = peer.FlushSend();
        if (!flushed) {
            RemovePeer(pid);
            return;
        }
        if (prev_state == PeerState::Connecting && peer.State() == PeerState::Handshaking) {
            if (settings_->encryption == EncryptionPolicy::Disable) {
                SendHandshake(peer, listen_port);
                (void)peer.FlushSend();
            } else {
                PeerHandshake hs{};
                hs.SetSupportsExtensions(true);
                hs.SetSupportsDht(!IsPrivate() && settings_->enable_dht);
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
    }

    if (HasEvent(events, PollEvents::Read) && peer.State() != PeerState::Connecting) {
        auto rec = peer.PumpRecv();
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

    if (peer.HasPendingWrite()) {
        if (auto flushed = peer.FlushSend(); !flushed) {
            RemovePeer(pid);
            return;
        }
    }

    if (peers_.contains(pid)) {
        (void)poller_->Update(handle, peer.DesiredPollEvents());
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
                    rx_c.ApplyInPlace(rx_tmp);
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
        if (remote_hs.info_hash != info_hash_ || remote_hs.peer_id == local_peer_id_) {
            peer.Close();
            return;
        }
        peer.ConsumeRx(kHandshakeSize);
        peer.SetPeerHandshake(remote_hs);
        peer.SetState(PeerState::Active);
        if (remote_hs.SupportsExtensions()) {
            SendExtendedHandshake(peer, 0U);
        }
        if (meta_.has_value()) {
            SendBitfield(peer);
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
                    metadata_fetcher_ = std::make_unique<MetadataFetcher>(info_hash_);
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
    if (peers_.contains(peer.Id())) {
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
    const NativeSocketHandle h = pit->second->NativeHandle();
    if (metadata_fetcher_) {
        metadata_fetcher_->CancelPeer(peer_id);
    }
    if (picker_) {
        picker_->CancelPeerRequests(peer_id);
        picker_->OnPeerRemoved(pit->second->PeerPieces());
    }
    (void)poller_->Remove(h);
    handle_to_peer_.erase(h);
    pit->second->Close();
    peers_.erase(pit);
}

void TorrentSession::ShutdownAllPeers() {
    for (auto& [_, peer] : peers_) {
        (void)poller_->Remove(peer->NativeHandle());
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
            if (picker_->IsComplete() && state_ == TorrentState::Downloading) {
                state_ = TorrentState::Seeding;
                disk_->AsyncFlushTorrent(id_);
            }
        } else {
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
    if (const auto* mr = std::get_if<DiskMoveResult>(&comp)) {
        if (mr->error.has_value()) {
            state_ = TorrentState::Error;
            error_message_ = mr->error->message;
            return;
        }
        save_path_ = mr->new_save_path;
        if (!resume_after_move_) {
            state_ = TorrentState::Paused;
        } else if (picker_ && picker_->IsComplete()) {
            state_ = TorrentState::Seeding;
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
}

std::uint64_t TorrentSession::ComputeLeftBytes() const noexcept {
    if (!meta_.has_value() || !picker_) {
        return 0ULL;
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

void TorrentSession::OnTick(
    std::chrono::steady_clock::time_point now,
    std::uint16_t listen_port,
    RateLimiter& /*global_dl_limiter*/,
    RateLimiter& /*global_ul_limiter*/
) {
    if (state_ == TorrentState::Paused || state_ == TorrentState::Error) {
        last_tick_ = now;
        return;
    }

    const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
    if (elapsed >= 0.25) {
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
        total_dl_bps_ = dl_sum;
        total_ul_bps_ = ul_sum;
        last_tick_ = now;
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

    if (now >= next_pex_ && !IsPrivate() && settings_->enable_pex) {
        next_pex_ = now + std::chrono::seconds(60);
        const auto eps = ConnectedPeerEndpoints();
        if (auto pex_msg = pex_state_.BuildDeltaMessage(eps); pex_msg.has_value()) {
            for (auto& [_, peer] : peers_) {
                if (peer->State() == PeerState::Active && peer->peer_ut_pex_id.has_value()) {
                    peer->QueueMessage(WireExtended{*peer->peer_ut_pex_id, *pex_msg});
                    (void)peer->FlushSend();
                    (void)poller_->Update(peer->NativeHandle(), peer->DesiredPollEvents());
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
                (void)it->second->FlushSend();
                (void)poller_->Update(it->second->NativeHandle(), it->second->DesiredPollEvents());
            }
        }
        for (std::uint64_t cid : dec.to_choke) {
            if (auto it = peers_.find(cid); it != peers_.end()) {
                it->second->am_choking = true;
                it->second->QueueMessage(WireChoke{});
                (void)it->second->FlushSend();
                (void)poller_->Update(it->second->NativeHandle(), it->second->DesiredPollEvents());
            }
        }
        next_choke_ = now + std::chrono::seconds(10);
    }

    if (state_ == TorrentState::Seeding && settings_->seed_ratio_limit > 0.0 &&
        downloaded_bytes_ > 0ULL) {
        const double ratio =
            static_cast<double>(uploaded_bytes_) / static_cast<double>(downloaded_bytes_);
        if (ratio >= settings_->seed_ratio_limit) {
            Pause();
        }
    }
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
    res.name = display_name_;
    res.save_path = save_path_.string();
    if (picker_) {
        res.have_pieces = picker_->HavePieces();
    }
    res.file_priorities = file_priorities_;
    res.uploaded_bytes = uploaded_bytes_;
    res.downloaded_bytes = downloaded_bytes_;
    res.paused = (state_ == TorrentState::Paused);
    res.sequential = sequential_;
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
    snap.info_hash_hex = ToHex(info_hash_);
    std::vector<std::string> flat_trackers;
    for (const auto& tier : tracker_tiers_) {
        for (const auto& url : tier) {
            flat_trackers.push_back(url);
        }
    }
    snap.magnet_uri = FormatMagnetUri(info_hash_, display_name_, flat_trackers);
    snap.name = display_name_;
    snap.save_path = save_path_.string();
    snap.state = state_;
    snap.error_message = error_message_;
    snap.uploaded_bytes = uploaded_bytes_;
    snap.downloaded_bytes = downloaded_bytes_;
    snap.download_bps = total_dl_bps_;
    snap.upload_bps = total_ul_bps_;
    snap.sequential = sequential_;
    snap.trackers = tracker_statuses_;

    if (meta_.has_value()) {
        snap.total_bytes = meta_->total_length;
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
            .choked_by_peer = p->peer_choking,
            .choking_peer = p->am_choking
        });
    }

    return snap;
}

} // namespace harbour
