#include "session/torrent_session.hpp"

#include <algorithm>
#include <cstring>

#include "crypto/merkle_tree.hpp"
#include "peer/utp_transport.hpp"

namespace harbour {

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
        peer.QueueMessage(
            WireHashRequest{req.pieces_root, base_layer, req.next_index, chunk, proof_layers});
        req.in_flight = true;
        req.peer_id = peer.Id();
        req.sent_at = now;
        break;
    }
}

void TorrentSession::OnSocketReady(NativeSocketHandle handle, PollEvents events,
                                   std::uint16_t listen_port) {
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
            peer.State() == PeerState::Connecting ? 65536U : AllowedUploadBytes(262144U);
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
        const std::size_t dl_budget = AllowedDownloadBytes(262144U);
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
        const std::size_t ul_budget = AllowedUploadBytes(262144U);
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
            desired = static_cast<PollEvents>(static_cast<std::uint8_t>(desired) &
                                              ~static_cast<std::uint8_t>(PollEvents::Read));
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
            if (consumed > 0U) {
                peer.ConsumeRx(consumed);
                continue;
            }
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
            if (super_seeder_) {
                super_seeder_->OnPeerHave(peer.Id(), m->piece_index);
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
        }
        UpdateInterest(peer);
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireBitfield>(&msg)) {
        if (!meta_.has_value()) {
            peer.deferred_bitfield = m->bitfield;
            peer.deferred_have_all = false;
            peer.deferred_have_none = false;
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
        if (super_seeder_) {
            super_seeder_->OnPeerBitfield(peer.Id(), peer.PeerPieces());
            MaybeOfferSuperSeedPiece(peer);
        }
        UpdateInterest(peer);
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireRequest>(&msg)) {
        if (!picker_ || !meta_.has_value()) {
            if (peer.peer_supports_fast) {
                peer.QueueMessage(WireRejectRequest{m->index, m->begin, m->length});
            }
            return;
        }
        const bool allowed_while_choked =
            peer.peer_supports_fast &&
            std::ranges::find(peer.local_allowed_fast, m->index) != peer.local_allowed_fast.end();
        const bool valid_bounds = m->index < meta_->PieceCount() && m->length > 0U &&
                                  m->length <= kBlockSize &&
                                  m->begin + m->length <= meta_->PieceSize(m->index);
        const bool have_piece = valid_bounds && picker_->HavePieces()[m->index];
        const bool super_blocked = super_seeding_ && state_ == TorrentState::Seeding &&
                                   super_seeder_ &&
                                   !super_seeder_->IsPieceAllowedForPeer(peer.Id(), m->index);
        if ((peer.am_choking && !allowed_while_choked) || !valid_bounds || !have_piece ||
            super_blocked) {
            if (peer.peer_supports_fast) {
                peer.QueueMessage(WireRejectRequest{m->index, m->begin, m->length});
            }
            return;
        }
        disk_->AsyncReadBlock(id_, m->index, m->begin, m->length, peer.Id());
        return;
    }
    if (std::holds_alternative<WireHaveAll>(msg)) {
        if (!meta_.has_value()) {
            peer.deferred_have_all = true;
            peer.deferred_have_none = false;
            peer.deferred_bitfield.reset();
            return;
        }
        if (picker_ && peer.PeerHaveCount() > 0U) {
            picker_->OnPeerRemoved(peer.PeerPieces());
        }
        peer.SetPeerHasAll();
        if (picker_) {
            picker_->AddPeerBitfield(peer.PeerPieces());
        }
        if (super_seeder_) {
            super_seeder_->OnPeerBitfield(peer.Id(), peer.PeerPieces());
            MaybeOfferSuperSeedPiece(peer);
        }
        UpdateInterest(peer);
        FillPipeline(peer);
        return;
    }
    if (std::holds_alternative<WireHaveNone>(msg)) {
        if (!meta_.has_value()) {
            peer.deferred_have_none = true;
            peer.deferred_have_all = false;
            peer.deferred_bitfield.reset();
            return;
        }
        if (picker_ && peer.PeerHaveCount() > 0U) {
            picker_->OnPeerRemoved(peer.PeerPieces());
        }
        peer.SetPeerHasNone();
        UpdateInterest(peer);
        return;
    }
    if (const auto* m = std::get_if<WireRejectRequest>(&msg)) {
        const BlockId rejected{m->index, m->begin, m->length};
        std::erase_if(peer.outbound_requests, [&](const PeerConnection::OutboundRequest& r) {
            return r.block == rejected;
        });
        if (picker_) {
            picker_->CancelBlockRequest(rejected, peer.Id());
        }
        FillPipeline(peer);
        return;
    }
    if (const auto* m = std::get_if<WireAllowedFast>(&msg)) {
        if (meta_.has_value() && m->piece_index >= meta_->PieceCount()) {
            return;
        }
        if (peer.peer_allowed_fast.size() < 64U &&
            std::ranges::find(peer.peer_allowed_fast, m->piece_index) ==
                peer.peer_allowed_fast.end()) {
            peer.peer_allowed_fast.push_back(m->piece_index);
        }
        if (meta_.has_value()) {
            FillPipeline(peer);
        }
        return;
    }
    if (const auto* m = std::get_if<WireSuggestPiece>(&msg)) {
        if (meta_.has_value() && m->piece_index >= meta_->PieceCount()) {
            return;
        }
        if (peer.peer_suggested_pieces.size() < 64U &&
            std::ranges::find(peer.peer_suggested_pieces, m->piece_index) ==
                peer.peer_suggested_pieces.end()) {
            peer.peer_suggested_pieces.push_back(m->piece_index);
        }
        if (meta_.has_value()) {
            FillPipeline(peer);
        }
        return;
    }
    if (auto* m = std::get_if<WirePiece>(&msg)) {
        if (!picker_ || !meta_.has_value()) {
            return;
        }
        const std::size_t block_len = m->block.size();
        peer.RecordDownloadBytes(block_len);
        peer.last_piece_time = std::chrono::steady_clock::now();
        peer.snubbed = false;

        const bool was_requested =
            std::any_of(peer.outbound_requests.begin(), peer.outbound_requests.end(),
                        [&](const PeerConnection::OutboundRequest& r) {
                            return r.block.piece == m->index && r.block.offset == m->begin;
                        });
        const bool already_have =
            m->index < picker_->HavePieces().size() && picker_->HavePieces()[m->index];
        if (!was_requested || already_have) {
            wasted_bytes_ += block_len;
            if (on_traffic_) {
                on_traffic_(0ULL, 0ULL, block_len, 0ULL, 0ULL);
            }
            FillPipeline(peer);
            return;
        }

        downloaded_bytes_ += block_len;
        if (on_traffic_) {
            on_traffic_(block_len, 0ULL, 0ULL, 0ULL, 0ULL);
        }

        std::erase_if(peer.outbound_requests, [&](const PeerConnection::OutboundRequest& r) {
            return r.block.piece == m->index && r.block.offset == m->begin;
        });

        const auto cancels = picker_->TakeEndgameCancellations(m->index, m->begin, peer.Id());
        for (const auto& [other_id, blk] : cancels) {
            if (auto it = peers_.find(other_id); it != peers_.end()) {
                it->second->QueueMessage(WireCancel{blk.piece, blk.offset, blk.length});
                std::erase_if(
                    it->second->outbound_requests,
                    [&](const PeerConnection::OutboundRequest& x) { return x.block == blk; });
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
            if (!ehs)
                return;
            peer.peer_ut_metadata_id = ehs->ut_metadata_id;
            peer.peer_ut_pex_id = ehs->ut_pex_id;
            peer.peer_ut_holepunch_id = ehs->ut_holepunch_id;
            peer.peer_listen_port = ehs->listen_port;
            peer.peer_metadata_size = ehs->metadata_size;
            if (!ehs->client_version.empty()) {
                peer.peer_client_version = ehs->client_version;
            }
            peer.peer_upload_only = ehs->upload_only;
            const bool local_upload_only =
                (state_ == TorrentState::Seeding || (picker_ && picker_->IsComplete())) &&
                (!picker_ || picker_->HaveWantedCount() > 0U);
            if (peer.peer_upload_only && local_upload_only) {
                if (!peer.seed_close_at.has_value()) {
                    peer.seed_close_at =
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                }
            } else {
                peer.seed_close_at.reset();
            }
            if (ehs->reqq.has_value()) {
                peer.peer_reqq = *ehs->reqq;
            }
            if (ehs->your_ip.has_value() && on_external_ip_) {
                on_external_ip_(peer.RemoteEndpoint().ip, *ehs->your_ip);
            }

            if (!meta_.has_value() && ehs->metadata_size > 0U && ehs->ut_metadata_id.has_value()) {
                if (!metadata_fetcher_) {
                    metadata_fetcher_ =
                        std::make_unique<MetadataFetcher>(info_hash_v1_, info_hash_v2_);
                }
                metadata_fetcher_->SetTotalSize(ehs->metadata_size);
                const auto reqs = metadata_fetcher_->PickRequests(peer.Id(), 4U);
                for (std::uint32_t idx : reqs) {
                    peer.QueueMessage(
                        WireExtended{*ehs->ut_metadata_id, EncodeMetadataRequest(idx)});
                }
            }
            return;
        }
        if (m->ext_id == kLocalUtMetadataId) {
            auto mmsg = ParseMetadataMessage(m->payload);
            if (!mmsg)
                return;
            if (mmsg->type == MetadataMsgType::Request) {
                if (!peer.peer_ut_metadata_id.has_value())
                    return;
                if (!meta_.has_value()) {
                    peer.QueueMessage(
                        WireExtended{*peer.peer_ut_metadata_id, EncodeMetadataReject(mmsg->piece)});
                    return;
                }
                const std::uint64_t off =
                    static_cast<std::uint64_t>(mmsg->piece) * kMetadataPieceSize;
                if (off >= meta_->raw_info_bytes.size()) {
                    peer.QueueMessage(
                        WireExtended{*peer.peer_ut_metadata_id, EncodeMetadataReject(mmsg->piece)});
                    return;
                }
                const std::size_t len =
                    std::min<std::size_t>(kMetadataPieceSize, meta_->raw_info_bytes.size() -
                                                                  static_cast<std::size_t>(off));
                peer.QueueMessage(WireExtended{
                    *peer.peer_ut_metadata_id,
                    EncodeMetadataData(
                        mmsg->piece, static_cast<std::uint32_t>(meta_->raw_info_bytes.size()),
                        std::span<const std::byte>(meta_->raw_info_bytes.data() + off, len))});
            } else if (mmsg->type == MetadataMsgType::Data && !meta_.has_value() &&
                       metadata_fetcher_) {
                auto done = metadata_fetcher_->OnPieceData(mmsg->piece, mmsg->data);
                if (done.has_value() && done->has_value()) {
                    if (metadata_preview_only_) {
                        preview_meta_ = std::move(**done);
                        metadata_fetcher_.reset();
                        ShutdownAllPeers();
                        state_ = TorrentState::Paused;
                    } else {
                        TorrentMeta meta = std::move(**done);
                        std::vector<FilePriority> initial_prios;
                        if (!magnet_select_only_.empty()) {
                            initial_prios =
                                BuildFilePrioritiesFromMagnet(meta, magnet_select_only_);
                        }
                        InitializeWithMeta(std::move(meta), std::move(initial_prios));
                    }
                } else if (peer.peer_ut_metadata_id.has_value()) {
                    const auto reqs = metadata_fetcher_->PickRequests(peer.Id(), 4U);
                    for (std::uint32_t idx : reqs) {
                        peer.QueueMessage(
                            WireExtended{*peer.peer_ut_metadata_id, EncodeMetadataRequest(idx)});
                    }
                }
            } else if (mmsg->type == MetadataMsgType::Reject && metadata_fetcher_) {
                metadata_fetcher_->OnPieceReject(mmsg->piece, peer.Id());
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
            return;
        }
        if (m->ext_id == kLocalUtHolepunchId) {
            if (!CanUseHolepunch()) {
                return;
            }
            auto hp = ParseHolepunchMessage(m->payload);
            if (!hp) {
                return;
            }
            if (hp->type == HolepunchMsgType::Rendezvous) {
                if (!peer.peer_ut_holepunch_id.has_value()) {
                    return;
                }
                if (ip_filter_ && ip_filter_->IsBlocked(hp->endpoint.ip)) {
                    if (blocked_counter_ != nullptr) {
                        blocked_counter_->fetch_add(1U, std::memory_order_relaxed);
                    }
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_holepunch_id,
                        EncodeHolepunchMessage(HolepunchMessage{
                            HolepunchMsgType::Error, hp->endpoint, HolepunchError::NotConnected})});
                    FlushAndUpdatePeer(peer);
                    return;
                }
                if (MatchesEndpoint(peer, hp->endpoint)) {
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_holepunch_id,
                        EncodeHolepunchMessage(HolepunchMessage{
                            HolepunchMsgType::Error, hp->endpoint, HolepunchError::NoSelf})});
                    FlushAndUpdatePeer(peer);
                    return;
                }
                PeerConnection* target = nullptr;
                for (const auto& [pid, p] : peers_) {
                    if (pid != peer.Id() && p->State() == PeerState::Active &&
                        MatchesEndpoint(*p, hp->endpoint)) {
                        target = p.get();
                        break;
                    }
                }
                if (target == nullptr) {
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_holepunch_id,
                        EncodeHolepunchMessage(HolepunchMessage{
                            HolepunchMsgType::Error, hp->endpoint, HolepunchError::NoSuchPeer})});
                    FlushAndUpdatePeer(peer);
                    return;
                }
                if (!target->peer_ut_holepunch_id.has_value()) {
                    peer.QueueMessage(WireExtended{
                        *peer.peer_ut_holepunch_id,
                        EncodeHolepunchMessage(HolepunchMessage{
                            HolepunchMsgType::Error, hp->endpoint, HolepunchError::NoSupport})});
                    FlushAndUpdatePeer(peer);
                    return;
                }
                const Endpoint sender_ep = PeerReachableEndpoint(peer);
                const Endpoint target_ep = PeerReachableEndpoint(*target);
                peer.QueueMessage(
                    WireExtended{*peer.peer_ut_holepunch_id,
                                 EncodeHolepunchMessage(HolepunchMessage{
                                     HolepunchMsgType::Connect, target_ep, HolepunchError::None})});
                target->QueueMessage(
                    WireExtended{*target->peer_ut_holepunch_id,
                                 EncodeHolepunchMessage(HolepunchMessage{
                                     HolepunchMsgType::Connect, sender_ep, HolepunchError::None})});
                EmitLog(LogLevel::Info, LogCategory::Network,
                        std::format("ut_holepunch relay: {} <-> {}", sender_ep.ToString(),
                                    target_ep.ToString()));
                FlushAndUpdatePeer(peer);
                FlushAndUpdatePeer(*target);
            } else if (hp->type == HolepunchMsgType::Connect) {
                if (hp->endpoint.port == 0U ||
                    peers_.size() >= settings_->max_connections_per_torrent) {
                    return;
                }
                if (ip_filter_ && ip_filter_->IsBlocked(hp->endpoint.ip)) {
                    if (blocked_counter_ != nullptr) {
                        blocked_counter_->fetch_add(1U, std::memory_order_relaxed);
                    }
                    return;
                }
                for (const auto& [_, p] : peers_) {
                    if (MatchesEndpoint(*p, hp->endpoint)) {
                        return;
                    }
                }
                const UtpStreamId sid = utp_manager_->Connect(hp->endpoint);
                auto transport = std::make_unique<UtpTransport>(*utp_manager_, sid, hp->endpoint);
                const std::uint64_t new_pid = next_peer_id_++;
                auto new_peer =
                    std::make_unique<PeerConnection>(new_pid, std::move(transport), false);
                if (meta_.has_value()) {
                    new_peer->InitBitfield(meta_->PieceCount());
                }
                peers_.insert_or_assign(new_pid, std::move(new_peer));
                EmitLog(LogLevel::Info, LogCategory::Network,
                        std::format("ut_holepunch connect -> {}", hp->endpoint.ToString()));
            } else if (hp->type == HolepunchMsgType::Error) {
                EmitLog(LogLevel::Warning, LogCategory::Network,
                        std::format("ut_holepunch error {} from {} for {}",
                                    static_cast<std::uint32_t>(hp->error),
                                    peer.RemoteEndpoint().ToString(), hp->endpoint.ToString()));
            }
        }
        return;
    }
    if (const auto* m = std::get_if<WireHashRequest>(&msg)) {
        if (!meta_.has_value() || !meta_->HasV2() || !picker_) {
            peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length,
                                             m->proof_layers});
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
            peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length,
                                             m->proof_layers});
            return;
        }
        const std::uint32_t pl_height = PieceLayerHeight(meta_->piece_length);
        const std::uint32_t fpieces = static_cast<std::uint32_t>(
            (file->length + meta_->piece_length - 1ULL) / meta_->piece_length);
        if (m->base_layer == pl_height) {
            const auto pl_it = meta_->piece_layers.find(m->pieces_root);
            if (pl_it == meta_->piece_layers.end() || m->index >= fpieces) {
                peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length,
                                                 m->proof_layers});
                return;
            }
            const auto& layer = pl_it->second;
            const std::uint32_t avail = static_cast<std::uint32_t>(
                std::min<std::size_t>(m->length, layer.size() - m->index));
            std::vector<Sha256Hash> out_hashes(layer.begin() + m->index,
                                               layer.begin() + m->index + avail);
            const std::uint32_t span = NextPow2U32(avail);
            while (out_hashes.size() < span) {
                out_hashes.push_back(MerkleZeroHash(pl_height));
            }
            if (m->proof_layers > 0U) {
                const auto uncles =
                    BuildUncleProof(layer, pl_height, m->index, span, m->proof_layers);
                out_hashes.insert(out_hashes.end(), uncles.begin(), uncles.end());
            }
            peer.QueueMessage(WireHashes{m->pieces_root, m->base_layer, m->index, m->length,
                                         m->proof_layers, std::move(out_hashes)});
            return;
        }
        if (m->base_layer == 0U) {
            const std::uint32_t blocks_per_piece =
                std::max(1U, meta_->piece_length / kMerkleBlockSize);
            const std::uint32_t local_piece = m->index / blocks_per_piece;
            const std::uint32_t global_piece = file->first_piece + local_piece;
            if (local_piece >= fpieces || global_piece >= picker_->HavePieces().size() ||
                !picker_->HavePieces()[global_piece]) {
                peer.QueueMessage(WireHashReject{m->pieces_root, m->base_layer, m->index, m->length,
                                                 m->proof_layers});
                return;
            }
            const std::uint64_t tag = next_hash_req_tag_++;
            outbound_block_hash_reqs_.emplace(tag, OutboundBlockHashReq{peer.Id(), m->pieces_root,
                                                                        m->index, m->length,
                                                                        m->proof_layers});
            disk_->AsyncComputePieceBlockHashes(id_, global_piece, tag);
            return;
        }
        peer.QueueMessage(
            WireHashReject{m->pieces_root, m->base_layer, m->index, m->length, m->proof_layers});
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
                if (req.pieces_root != m->pieces_root || !req.in_flight ||
                    req.next_index != m->index) {
                    continue;
                }
                req.in_flight = false;
                const std::uint32_t remaining = req.piece_count - req.next_index;
                const std::uint32_t take = std::min(remaining, m->length);
                const std::uint32_t data_cnt =
                    std::min<std::uint32_t>(static_cast<std::uint32_t>(m->hashes.size()),
                                            std::min(m->length, NextPow2U32(take)));
                const auto data_span = std::span<const Sha256Hash>(m->hashes.data(), data_cnt);
                const auto uncle_span = std::span<const Sha256Hash>(m->hashes.data() + data_cnt,
                                                                    m->hashes.size() - data_cnt);
                if (!uncle_span.empty() && !VerifyMerkleProof(req.pieces_root, pl_height, m->index,
                                                              data_span, uncle_span)) {
                    break;
                }
                for (std::uint32_t k = 0; k < take && k < data_cnt; ++k) {
                    req.collected.push_back(m->hashes[k]);
                }
                req.next_index += take;
                if (req.next_index >= req.piece_count) {
                    if (ComputeFileRootFromPieceLayer(req.collected, meta_->piece_length) ==
                        req.pieces_root) {
                        meta_->piece_layers.emplace(req.pieces_root, std::move(req.collected));
                        pending_layer_reqs_.erase(pending_layer_reqs_.begin() +
                                                  static_cast<std::ptrdiff_t>(idx));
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
            const std::uint32_t blocks_per_piece =
                std::max(1U, meta_->piece_length / kMerkleBlockSize);
            for (auto it = pending_block_recovery_.begin(); it != pending_block_recovery_.end();
                 ++it) {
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
                const auto remote_blocks =
                    std::span<const Sha256Hash>(m->hashes.data(), expected_blocks);
                if (ComputePieceRootFromBlocks(remote_blocks, meta_->piece_length,
                                               rec.pad_to_piece_length) !=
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
                for (const auto& [pid, _] : peers_)
                    ids.push_back(pid);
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

} // namespace harbour
