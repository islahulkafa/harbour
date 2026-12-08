#include "dht/dht_node.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

#include "crypto/random.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

DhtNode::DhtNode(
    NativeSocket socket,
    Endpoint local_ep,
    NodeId self_id,
    PeerCallback on_peers,
    SendCallback send_fn
)
    : socket_(std::move(socket)),
      local_ep_(local_ep),
      table_(self_id),
      on_peers_(std::move(on_peers)),
      send_fn_(std::move(send_fn)) {
    (void)FillRandomBytes(secret_cur_);
    secret_prev_ = secret_cur_;
}

std::unique_ptr<DhtNode> DhtNode::CreateShared(
    const Endpoint& local_ep,
    SendCallback send_fn,
    PeerCallback on_peers
) {
    NodeId self_id{};
    (void)FillRandomBytes(self_id);
    return std::unique_ptr<DhtNode>(new DhtNode(
        NativeSocket{},
        local_ep,
        self_id,
        std::move(on_peers),
        std::move(send_fn)
    ));
}

bool DhtNode::SendPacket(std::span<const std::byte> data, const Endpoint& ep) {
    if (send_fn_) {
        return send_fn_(data, ep);
    }
    return socket_.SendTo(data, ep).has_value();
}

Result<std::unique_ptr<DhtNode>> DhtNode::Create(const Endpoint& bind_ep, PeerCallback on_peers) {
    auto sock = NativeSocket::CreateUdp(bind_ep.ip.IsV6());
    if (!sock) {
        return std::unexpected(sock.error());
    }
    (void)sock->SetNonBlocking(true);
    (void)sock->SetReuseAddr(true);
    if (auto b = sock->Bind(bind_ep); !b) {
        if (auto b2 = sock->Bind(Endpoint{bind_ep.ip, 0}); !b2) {
            return std::unexpected(b2.error());
        }
    }
    auto local = sock->LocalEndpoint();
    if (!local) {
        return std::unexpected(local.error());
    }

    NodeId self_id{};
    (void)FillRandomBytes(self_id);
    return std::unique_ptr<DhtNode>(
        new DhtNode(std::move(*sock), *local, self_id, std::move(on_peers))
    );
}

std::string DhtNode::NextTxId() {
    const std::uint32_t v = tx_seq_++;
    return std::format("{:x}", v);
}

std::string DhtNode::ComputeToken(
    const IpAddress& ip,
    const std::array<std::byte, 16>& secret
) const {
    const std::string ip_str = ip.ToString();
    Sha1 sha;
    sha.Update(secret);
    sha.Update(ip_str);
    const auto digest = sha.Finalize();
    return std::string(reinterpret_cast<const char*>(digest.data()), 8U);
}

bool DhtNode::VerifyToken(const IpAddress& ip, std::string_view token) const {
    return token == ComputeToken(ip, secret_cur_) || token == ComputeToken(ip, secret_prev_);
}

void DhtNode::BootstrapDefaults() {
    const std::array<std::pair<std::string_view, std::uint16_t>, 3> seeds{
        std::pair{"router.bittorrent.com", 6881},
        std::pair{"dht.transmissionbt.com", 6881},
        std::pair{"router.utorrent.com", 6881}
    };
    std::vector<Endpoint> eps;
    for (const auto& [host, port] : seeds) {
        if (auto res = ResolveHost(host, port); res.has_value()) {
            for (const auto& ep : *res) {
                if (ep.ip.IsV4()) {
                    eps.push_back(ep);
                    break;
                }
            }
        }
    }
    BootstrapFrom(eps);
}

void DhtNode::BootstrapFrom(std::span<const Endpoint> seeds) {
    for (const auto& ep : seeds) {
        const std::string tx = NextTxId();
        const auto pkt = KrpcCodec::BuildFindNodeQuery(tx, table_.SelfId(), table_.SelfId());
        if (SendPacket(pkt, ep)) {
            pending_queries_.insert_or_assign(
                tx,
                PendingQuery{"find_node", table_.SelfId(), ep, std::nullopt, 0ULL, std::chrono::steady_clock::now()}
            );
        }
    }
}

void DhtNode::Ping(const Endpoint& ep) {
    const std::string tx = NextTxId();
    const auto pkt = KrpcCodec::BuildPingQuery(tx, table_.SelfId());
    if (SendPacket(pkt, ep)) {
        pending_queries_.insert_or_assign(
            tx,
            PendingQuery{"ping", {}, ep, std::nullopt, 0ULL, std::chrono::steady_clock::now()}
        );
    }
}

void DhtNode::StartGetPeersLookup(
    const InfoHash& info_hash,
    std::uint16_t announce_port,
    bool announce_when_found,
    PeerCallback override_cb
) {
    const std::uint64_t lid = next_lookup_id_++;
    LookupState state;
    state.id = lid;
    state.info_hash = info_hash;
    state.announce_port = announce_port;
    state.announce = announce_when_found;
    state.callback = override_cb ? std::move(override_cb) : on_peers_;
    state.started_at = std::chrono::steady_clock::now();

    const auto closest = table_.FindClosest(info_hash, 8U);
    for (const auto& c : closest) {
        state.candidates.push_back(DhtNodeInfo{c.id, c.ep});
    }
    auto [it, _] = active_lookups_.insert_or_assign(lid, std::move(state));
    AdvanceLookup(it->second);
}

void DhtNode::AdvanceLookup(LookupState& lookup) {
    std::ranges::sort(lookup.candidates, [&](const DhtNodeInfo& a, const DhtNodeInfo& b) {
        return DistanceLess(lookup.info_hash, a.id, b.id);
    });

    std::size_t sent = 0;
    for (const auto& cand : lookup.candidates) {
        if (sent >= 3U) {
            break;
        }
        if (lookup.queried_eps.contains(cand.ep)) {
            continue;
        }
        lookup.queried_eps.insert(cand.ep);
        const std::string tx = NextTxId();
        const auto pkt = KrpcCodec::BuildGetPeersQuery(tx, table_.SelfId(), lookup.info_hash);
        if (SendPacket(pkt, cand.ep)) {
            pending_queries_.insert_or_assign(
                tx,
                PendingQuery{
                    "get_peers",
                    lookup.info_hash,
                    cand.ep,
                    cand.id,
                    lookup.id,
                    std::chrono::steady_clock::now()
                }
            );
            ++sent;
        }
    }
}

void DhtNode::OnReadable() {
    std::array<std::byte, 4096> buf{};
    while (true) {
        auto rec = socket_.RecvFrom(buf);
        if (!rec || !rec->has_value()) {
            break;
        }
        const auto [len, from] = **rec;
        HandleDatagram(std::span<const std::byte>(buf.data(), len), from);
    }
}

void DhtNode::HandleDatagram(std::span<const std::byte> data, const Endpoint& from) {
    auto parsed = KrpcCodec::Parse(data);
    if (!parsed) {
        return;
    }
    if (parsed->type == KrpcType::Query) {
        HandleQuery(*parsed, from);
    } else if (parsed->type == KrpcType::Response) {
        HandleResponse(*parsed, from);
    }
}

void DhtNode::HandleQuery(const KrpcMessage& msg, const Endpoint& from) {
    (void)table_.InsertOrUpdate(msg.sender_id, from, std::chrono::steady_clock::now());

    if (msg.method == "ping") {
        (void)SendPacket(KrpcCodec::BuildPingResponse(msg.transaction_id, table_.SelfId()), from);
        return;
    }
    if (msg.method == "find_node") {
        const auto closest = table_.FindClosest(msg.target_or_info_hash, 8U);
        std::vector<DhtNodeInfo> nodes;
        nodes.reserve(closest.size());
        for (const auto& c : closest) {
            nodes.push_back(DhtNodeInfo{c.id, c.ep});
        }
        (void)SendPacket(
            KrpcCodec::BuildFindNodeResponse(msg.transaction_id, table_.SelfId(), nodes),
            from
        );
        return;
    }
    if (msg.method == "get_peers") {
        const std::string tok = ComputeToken(from.ip, secret_cur_);
        std::vector<Endpoint> peers;
        if (const auto it = peer_store_.find(msg.target_or_info_hash); it != peer_store_.end()) {
            peers = it->second;
        }
        const auto closest = table_.FindClosest(msg.target_or_info_hash, 8U);
        std::vector<DhtNodeInfo> nodes;
        nodes.reserve(closest.size());
        for (const auto& c : closest) {
            nodes.push_back(DhtNodeInfo{c.id, c.ep});
        }
        (void)SendPacket(
            KrpcCodec::BuildGetPeersResponse(msg.transaction_id, table_.SelfId(), tok, peers, nodes),
            from
        );
        return;
    }
    if (msg.method == "announce_peer") {
        if (!VerifyToken(from.ip, msg.token)) {
            (void)SendPacket(
                KrpcCodec::BuildErrorResponse(msg.transaction_id, 203, "Invalid write token"),
                from
            );
            return;
        }
        const std::uint16_t port = msg.implied_port ? from.port : msg.announce_port;
        if (port != 0U) {
            auto& list = peer_store_[msg.target_or_info_hash];
            const Endpoint ep{from.ip, port};
            if (std::ranges::find(list, ep) == list.end()) {
                if (list.size() >= 100U) {
                    list.erase(list.begin());
                }
                list.push_back(ep);
            }
        }
        (void)SendPacket(KrpcCodec::BuildPingResponse(msg.transaction_id, table_.SelfId()), from);
    }
}

void DhtNode::HandleResponse(const KrpcMessage& msg, const Endpoint& from) {
    const auto now = std::chrono::steady_clock::now();
    const auto qit = pending_queries_.find(msg.transaction_id);
    if (qit == pending_queries_.end()) {
        return;
    }
    const PendingQuery pq = std::move(qit->second);
    pending_queries_.erase(qit);

    const auto ins = table_.InsertOrUpdate(msg.sender_id, from, now);
    if (ins.outcome == RoutingTable::InsertOutcome::NeedPingEvict && ins.evict_candidate.has_value()) {
        Ping(ins.evict_candidate->ep);
    }

    for (const auto& n : msg.nodes) {
        (void)table_.InsertOrUpdate(n.id, n.ep, now);
    }

    if (pq.lookup_id != 0ULL) {
        if (auto lit = active_lookups_.find(pq.lookup_id); lit != active_lookups_.end()) {
            LookupState& lookup = lit->second;
            if (!msg.peers.empty() && lookup.callback) {
                lookup.callback(lookup.info_hash, msg.peers);
            }
            if (lookup.announce && lookup.announce_port > 0U && !msg.token.empty()) {
                const std::string tx = NextTxId();
                const auto apkt = KrpcCodec::BuildAnnouncePeerQuery(
                    tx,
                    table_.SelfId(),
                    lookup.info_hash,
                    lookup.announce_port,
                    msg.token,
                    false
                );
                (void)SendPacket(apkt, from);
            }
            for (const auto& n : msg.nodes) {
                if (!lookup.queried_eps.contains(n.ep)) {
                    lookup.candidates.push_back(n);
                }
            }
            AdvanceLookup(lookup);
        }
    }
}

void DhtNode::OnTick(std::chrono::steady_clock::time_point now) {
    if (now - last_secret_rotate_ >= std::chrono::minutes(5)) {
        secret_prev_ = secret_cur_;
        (void)FillRandomBytes(secret_cur_);
        last_secret_rotate_ = now;
    }

    for (auto it = pending_queries_.begin(); it != pending_queries_.end();) {
        if (now - it->second.sent_at >= std::chrono::seconds(8)) {
            if (it->second.expected_node_id.has_value()) {
                table_.MarkFailed(*it->second.expected_node_id);
            }
            it = pending_queries_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = active_lookups_.begin(); it != active_lookups_.end();) {
        if (now - it->second.started_at >= std::chrono::seconds(20)) {
            it = active_lookups_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace harbour
