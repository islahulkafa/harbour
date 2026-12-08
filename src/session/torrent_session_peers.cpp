#include "session/torrent_session.hpp"

#include <algorithm>
#include <ranges>

#include "peer/socks5_transport.hpp"
#include "peer/tcp_transport.hpp"
#include "peer/utp_transport.hpp"

namespace harbour {

namespace {

constexpr std::size_t kRequestPipelineDepth = 16U;

} // namespace

void TorrentSession::EnsureSuperSeederInitialized() {
    if (!meta_.has_value() || super_seeder_) {
        return;
    }
    super_seeder_ = std::make_unique<SuperSeeder>(meta_->PieceCount());
    for (const auto& [pid, p] : peers_) {
        if (p->State() == PeerState::Active) {
            super_seeder_->OnPeerConnected(pid);
            super_seeder_->OnPeerBitfield(pid, p->PeerPieces());
        }
    }
}

void TorrentSession::MaybeOfferSuperSeedPiece(PeerConnection& peer) {
    if (!super_seeding_ || state_ != TorrentState::Seeding || !super_seeder_ ||
        peer.State() != PeerState::Active) {
        return;
    }
    if (const auto offer = super_seeder_->PickOfferForPeer(peer.Id(), peer.PeerPieces(),
                                                           std::chrono::steady_clock::now())) {
        peer.QueueMessage(WireHave{*offer});
        FlushAndUpdatePeer(peer);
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
    if (super_seeder_) {
        super_seeder_->OnPeerConnected(pid);
    }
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
            const bool try_utp_first = (peers_.size() % 2U) == 0U;
            const bool can_utp = utp_manager_ != nullptr &&
                                 (settings_->transport_mode == TransportMode::UtpOnly ||
                                  (settings_->transport_mode == TransportMode::PreferUtp &&
                                   try_utp_first && !utp_failed_endpoints_.contains(ep)));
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

void TorrentSession::PumpVirtualTransports(std::chrono::steady_clock::time_point /*now*/,
                                           std::uint16_t listen_port) {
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
                const bool should_fallback =
                    !peer.IsIncoming() && !settings_->proxy.enabled &&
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
    const std::uint32_t meta_size =
        meta_.has_value() ? static_cast<std::uint32_t>(meta_->raw_info_bytes.size()) : 0U;
    auto payload =
        EncodeExtendedHandshake(listen_port, meta_size, IsPrivate(), settings_->enable_pex);
    peer.QueueMessage(WireExtended{0U, std::move(payload)});
}

void TorrentSession::SendBitfield(PeerConnection& peer) {
    if (!picker_) {
        return;
    }
    if (super_seeding_ && state_ == TorrentState::Seeding) {
        EnsureSuperSeederInitialized();
        super_seeding_peers_.insert(peer.Id());
        MaybeOfferSuperSeedPiece(peer);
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
        peer.QueueMessage(need_any ? WireMessage{WireInterested{}}
                                   : WireMessage{WireNotInterested{}});
    }
}

void TorrentSession::FillPipeline(PeerConnection& peer) {
    if (!picker_ || state_ != TorrentState::Downloading || peer.peer_choking ||
        !peer.am_interested) {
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
        if (auto it = peers_.find(pid);
            it != peers_.end() && it->second->State() == PeerState::Active) {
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
    const bool mse_fallback = !pc.IsIncoming() && pc.State() == PeerState::MseHandshaking &&
                              settings_->encryption == EncryptionPolicy::Prefer &&
                              mse_failed_endpoints_.insert(pc.RemoteEndpoint()).second;
    const Endpoint ep = pc.RemoteEndpoint();
    const NativeSocketHandle h = pc.NativeHandle();
    super_seeding_peers_.erase(peer_id);
    if (super_seeder_) {
        super_seeder_->OnPeerDisconnected(peer_id);
    }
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

} // namespace harbour
