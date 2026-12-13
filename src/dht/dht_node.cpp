#include "dht/dht_node.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

#include "bencode/bencode.hpp"
#include "crypto/random.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

DhtNode::DhtNode(NativeSocket socket, Endpoint local_ep, NodeId self_id, PeerCallback on_peers,
                 SendCallback send_fn)
    : socket_(std::move(socket)), local_ep_(local_ep), is_ipv6_(local_ep.ip.IsV6()),
      table_(self_id), on_peers_(std::move(on_peers)), send_fn_(std::move(send_fn)) {
    (void)FillRandomBytes(secret_cur_);
    secret_prev_ = secret_cur_;
}

std::unique_ptr<DhtNode> DhtNode::CreateShared(const Endpoint& local_ep, SendCallback send_fn,
                                               PeerCallback on_peers,
                                               std::optional<NodeId> self_id) {
    NodeId resolved_id{};
    if (self_id.has_value()) {
        resolved_id = *self_id;
    } else {
        (void)FillRandomBytes(resolved_id);
    }
    return std::unique_ptr<DhtNode>(new DhtNode(NativeSocket{}, local_ep, resolved_id,
                                                std::move(on_peers), std::move(send_fn)));
}

bool DhtNode::SendPacket(std::span<const std::byte> data, const Endpoint& ep) {
    if (send_fn_) {
        return send_fn_(data, ep);
    }
    return socket_.SendTo(data, ep).has_value();
}

Result<std::unique_ptr<DhtNode>> DhtNode::Create(const Endpoint& bind_ep, PeerCallback on_peers,
                                                 std::optional<NodeId> self_id) {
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

    NodeId resolved_id{};
    if (self_id.has_value()) {
        resolved_id = *self_id;
    } else {
        (void)FillRandomBytes(resolved_id);
    }
    return std::unique_ptr<DhtNode>(
        new DhtNode(std::move(*sock), *local, resolved_id, std::move(on_peers)));
}

void DhtNode::LoadSeedNodes(std::span<const DhtNodeInfo> nodes) {
    const auto now = std::chrono::steady_clock::now();
    for (const auto& n : nodes) {
        if (n.ep.port != 0U && n.ep.ip.IsV6() == is_ipv6_) {
            (void)table_.InsertOrUpdate(n.id, n.ep, now);
        }
    }
}

std::vector<DhtNodeInfo> DhtNode::FindClosestNodes(const NodeId& target, std::size_t count) const {
    const auto closest = table_.FindClosest(target, count);
    std::vector<DhtNodeInfo> nodes;
    nodes.reserve(closest.size());
    for (const auto& c : closest) {
        nodes.push_back(DhtNodeInfo{c.id, c.ep});
    }
    return nodes;
}

std::vector<Endpoint> DhtNode::FindStoredPeers(const InfoHash& info_hash) const {
    if (const auto it = peer_store_.find(info_hash); it != peer_store_.end()) {
        return it->second;
    }
    return {};
}

std::vector<DhtNodeInfo> DhtNode::ExportContacts(std::size_t max_nodes) const {
    const auto now = std::chrono::steady_clock::now();
    const auto contacts = table_.ExportGoodNodes(now, max_nodes);
    std::vector<DhtNodeInfo> out;
    out.reserve(contacts.size());
    for (const auto& c : contacts) {
        out.push_back(DhtNodeInfo{c.id, c.ep});
    }
    return out;
}

std::vector<std::byte> DhtNode::EncodeState(std::span<const DhtNodeInfo> extra_nodes) const {
    const auto contacts = ExportContacts(256U);

    std::string nodes_v4;
    std::string nodes_v6;
    auto append_node = [&](const DhtNodeInfo& c) {
        if (c.ep.ip.IsV4()) {
            nodes_v4.append(reinterpret_cast<const char*>(c.id.data()), 20U);
            const auto& v4 = c.ep.ip.AsV4();
            nodes_v4.append(reinterpret_cast<const char*>(v4.data()), 4U);
            nodes_v4.push_back(static_cast<char>((c.ep.port >> 8U) & 0xFFU));
            nodes_v4.push_back(static_cast<char>(c.ep.port & 0xFFU));
        } else {
            nodes_v6.append(reinterpret_cast<const char*>(c.id.data()), 20U);
            const auto& v6 = c.ep.ip.AsV6();
            nodes_v6.append(reinterpret_cast<const char*>(v6.data()), 16U);
            nodes_v6.push_back(static_cast<char>((c.ep.port >> 8U) & 0xFFU));
            nodes_v6.push_back(static_cast<char>(c.ep.port & 0xFFU));
        }
    };
    for (const auto& c : contacts) {
        append_node(c);
    }
    for (const auto& c : extra_nodes) {
        append_node(c);
    }

    BencodeDict dict;
    dict.emplace("id", BencodeValue(std::string(
                           reinterpret_cast<const char*>(table_.SelfId().data()), 20U)));
    if (!nodes_v4.empty()) {
        dict.emplace("nodes", BencodeValue(std::move(nodes_v4)));
    }
    if (!nodes_v6.empty()) {
        dict.emplace("nodes6", BencodeValue(std::move(nodes_v6)));
    }
    return EncodeBencode(BencodeValue(std::move(dict)));
}

Result<DhtPersistedState> DhtNode::DecodeState(std::span<const std::byte> data) {
    auto parsed = DecodeBencode(data);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const auto* dict = parsed->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "DHT state root must be a dict");
    }
    const auto id_it = dict->find("id");
    if (id_it == dict->end() || !id_it->second.IsBytes() ||
        id_it->second.AsBytes()->size() != 20U) {
        return MakeError(ErrorCode::ParseError, "DHT state missing 20-byte self id");
    }

    DhtPersistedState state{};
    std::memcpy(state.self_id.data(), id_it->second.AsBytes()->data(), 20U);

    if (const auto n4_it = dict->find("nodes"); n4_it != dict->end() && n4_it->second.IsBytes()) {
        const auto& bytes = *n4_it->second.AsBytes();
        for (std::size_t off = 0U; off + 26U <= bytes.size(); off += 26U) {
            DhtNodeInfo info{};
            std::memcpy(info.id.data(), bytes.data() + off, 20U);
            IpAddress::V4Bytes v4{};
            std::memcpy(v4.data(), bytes.data() + off + 20U, 4U);
            const auto port =
                static_cast<std::uint16_t>((static_cast<std::uint8_t>(bytes[off + 24U]) << 8U) |
                                           static_cast<std::uint8_t>(bytes[off + 25U]));
            info.ep = Endpoint{IpAddress(v4), port};
            if (port != 0U) {
                state.nodes.push_back(info);
            }
        }
    }

    if (const auto n6_it = dict->find("nodes6"); n6_it != dict->end() && n6_it->second.IsBytes()) {
        const auto& bytes = *n6_it->second.AsBytes();
        for (std::size_t off = 0U; off + 38U <= bytes.size(); off += 38U) {
            DhtNodeInfo info{};
            std::memcpy(info.id.data(), bytes.data() + off, 20U);
            IpAddress::V6Bytes v6{};
            std::memcpy(v6.data(), bytes.data() + off + 20U, 16U);
            const auto port =
                static_cast<std::uint16_t>((static_cast<std::uint8_t>(bytes[off + 36U]) << 8U) |
                                           static_cast<std::uint8_t>(bytes[off + 37U]));
            info.ep = Endpoint{IpAddress(v6), port};
            if (port != 0U) {
                state.nodes.push_back(info);
            }
        }
    }

    return state;
}

std::string DhtNode::NextTxId() {
    const std::uint32_t v = tx_seq_++;
    return std::format("{:x}", v);
}

std::string DhtNode::ComputeToken(const IpAddress& ip,
                                  const std::array<std::byte, 16>& secret) const {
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
        std::pair{"router.bittorrent.com", 6881}, std::pair{"dht.transmissionbt.com", 6881},
        std::pair{"router.utorrent.com", 6881}};
    std::vector<Endpoint> eps;
    for (const auto& [host, port] : seeds) {
        if (auto res = ResolveHost(host, port); res.has_value()) {
            for (const auto& ep : *res) {
                if (ep.ip.IsV6() == is_ipv6_) {
                    eps.push_back(ep);
                    break;
                }
            }
        }
    }
    BootstrapFrom(eps);
}

void DhtNode::BootstrapFrom(std::span<const Endpoint> seeds) {
    StartFindNodeLookup(table_.SelfId(), seeds);
}

void DhtNode::StartFindNodeLookup(const NodeId& target, std::span<const Endpoint> extra_seeds) {
    const std::uint64_t lid = next_lookup_id_++;
    LookupState state;
    state.id = lid;
    state.info_hash = target;
    state.is_bootstrap = true;
    state.started_at = std::chrono::steady_clock::now();

    for (const auto& ep : extra_seeds) {
        if (ep.port == 0U || ep.ip.IsV6() != is_ipv6_) {
            continue;
        }
        state.queried_eps.insert(ep);
        const std::string tx = NextTxId();
        const auto pkt =
            KrpcCodec::BuildFindNodeQuery(tx, table_.SelfId(), target, !is_ipv6_, is_ipv6_);
        if (SendPacket(pkt, ep)) {
            pending_queries_.insert_or_assign(
                tx, PendingQuery{"find_node", target, ep, std::nullopt, lid, state.started_at});
            ++state.in_flight;
        }
    }

    const auto closest = table_.FindClosest(target, 8U);
    for (const auto& c : closest) {
        state.candidates.push_back(DhtNodeInfo{c.id, c.ep});
    }
    auto [it, _] = active_lookups_.insert_or_assign(lid, std::move(state));
    AdvanceLookup(it->second);
}

void DhtNode::Ping(const Endpoint& ep) {
    const std::string tx = NextTxId();
    const auto pkt = KrpcCodec::BuildPingQuery(tx, table_.SelfId());
    if (SendPacket(pkt, ep)) {
        pending_queries_.insert_or_assign(
            tx, PendingQuery{"ping", {}, ep, std::nullopt, 0ULL, std::chrono::steady_clock::now()});
    }
}

void DhtNode::ReportExternalIpVote(const IpAddress& reporter_ip, const IpAddress& observed_ip) {
    if (observed_ip.IsV6() != is_ipv6_) {
        return;
    }
    if (const auto consensus = ip_voter_.RecordVote(reporter_ip, observed_ip)) {
        if (!VerifyBep42NodeId(table_.SelfId(), *consensus)) {
            table_.ResetSelfId(GenerateBep42NodeId(*consensus));
        }
    }
}

void DhtNode::StartGetPeersLookup(const InfoHash& info_hash, std::uint16_t announce_port,
                                  bool announce_when_found, PeerCallback override_cb,
                                  bool is_seed) {
    const std::uint64_t lid = next_lookup_id_++;
    LookupState state;
    state.id = lid;
    state.info_hash = info_hash;
    state.announce_port = announce_port;
    state.announce = announce_when_found;
    state.is_seed = is_seed;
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
    const std::size_t max_queried = lookup.is_bootstrap ? 32U : 64U;
    if (lookup.queried_eps.size() >= max_queried) {
        return;
    }

    std::ranges::sort(lookup.candidates, [&](const DhtNodeInfo& a, const DhtNodeInfo& b) {
        return DistanceLess(lookup.info_hash, a.id, b.id);
    });

    for (const auto& cand : lookup.candidates) {
        if (lookup.in_flight >= 3U || lookup.queried_eps.size() >= max_queried) {
            break;
        }
        if (lookup.queried_eps.contains(cand.ep)) {
            continue;
        }
        lookup.queried_eps.insert(cand.ep);
        const std::string tx = NextTxId();
        const auto pkt = lookup.is_bootstrap
                             ? KrpcCodec::BuildFindNodeQuery(tx, table_.SelfId(), lookup.info_hash,
                                                             !is_ipv6_, is_ipv6_)
                             : KrpcCodec::BuildGetPeersQuery(tx, table_.SelfId(), lookup.info_hash,
                                                             !is_ipv6_, is_ipv6_, true);
        if (SendPacket(pkt, cand.ep)) {
            pending_queries_.insert_or_assign(
                tx, PendingQuery{lookup.is_bootstrap ? "find_node" : "get_peers", lookup.info_hash,
                                 cand.ep, cand.id, lookup.id, std::chrono::steady_clock::now()});
            ++lookup.in_flight;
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
    if (!msg.read_only && from.ip.IsV6() == is_ipv6_) {
        (void)table_.InsertOrUpdate(msg.sender_id, from, std::chrono::steady_clock::now());
    }

    const bool req_v4 = msg.has_want ? msg.want_v4 : !from.ip.IsV6();
    const bool req_v6 = msg.has_want ? msg.want_v6 : from.ip.IsV6();

    auto collect_nodes = [&](const NodeId& target) {
        std::vector<DhtNodeInfo> nodes;
        const bool need_self = (is_ipv6_ && req_v6) || (!is_ipv6_ && req_v4);
        if (need_self) {
            auto self_nodes = FindClosestNodes(target, 8U);
            nodes.insert(nodes.end(), self_nodes.begin(), self_nodes.end());
        }
        if (sibling_ != nullptr) {
            const bool need_sib = (sibling_->IsIpv6() && req_v6) || (!sibling_->IsIpv6() && req_v4);
            if (need_sib) {
                auto sib_nodes = sibling_->FindClosestNodes(target, 8U);
                nodes.insert(nodes.end(), sib_nodes.begin(), sib_nodes.end());
            }
        }
        return nodes;
    };

    if (msg.method == "ping") {
        (void)SendPacket(KrpcCodec::BuildPingResponse(msg.transaction_id, table_.SelfId(), from),
                         from);
        return;
    }
    if (msg.method == "find_node") {
        const auto nodes = collect_nodes(msg.target_or_info_hash);
        (void)SendPacket(KrpcCodec::BuildFindNodeResponse(msg.transaction_id, table_.SelfId(),
                                                          nodes, req_v4, req_v6, from),
                         from);
        return;
    }
    if (msg.method == "get_peers") {
        const std::string tok = ComputeToken(from.ip, secret_cur_);
        std::vector<Endpoint> peers;
        if ((is_ipv6_ && req_v6) || (!is_ipv6_ && req_v4)) {
            auto self_peers = FindStoredPeers(msg.target_or_info_hash);
            peers.insert(peers.end(), self_peers.begin(), self_peers.end());
        }
        if (sibling_ != nullptr &&
            ((sibling_->IsIpv6() && req_v6) || (!sibling_->IsIpv6() && req_v4))) {
            auto sib_peers = sibling_->FindStoredPeers(msg.target_or_info_hash);
            peers.insert(peers.end(), sib_peers.begin(), sib_peers.end());
        }
        std::optional<std::array<std::byte, 256>> bf_sd;
        std::optional<std::array<std::byte, 256>> bf_pe;
        if (msg.scrape) {
            DhtBloomFilter sd_filter;
            DhtBloomFilter pe_filter;
            if (const auto sit = seeder_store_.find(msg.target_or_info_hash);
                sit != seeder_store_.end()) {
                for (const auto& ep : sit->second) {
                    sd_filter.Insert(ep.ip);
                }
            }
            for (const auto& ep : peers) {
                pe_filter.Insert(ep.ip);
            }
            bf_sd = sd_filter.Bytes();
            bf_pe = pe_filter.Bytes();
        }
        const auto nodes = collect_nodes(msg.target_or_info_hash);
        (void)SendPacket(KrpcCodec::BuildGetPeersResponse(msg.transaction_id, table_.SelfId(), tok,
                                                          peers, nodes, req_v4, req_v6, from, bf_sd,
                                                          bf_pe),
                         from);
        return;
    }
    if (msg.method == "announce_peer") {
        if (!VerifyToken(from.ip, msg.token)) {
            (void)SendPacket(
                KrpcCodec::BuildErrorResponse(msg.transaction_id, 203, "Invalid write token"),
                from);
            return;
        }
        const std::uint16_t port = msg.implied_port ? from.port : msg.announce_port;
        if (port != 0U) {
            const Endpoint ep{from.ip, port};
            auto& target_store =
                msg.seed ? seeder_store_[msg.target_or_info_hash] : peer_store_[msg.target_or_info_hash];
            if (std::ranges::find(target_store, ep) == target_store.end()) {
                if (target_store.size() >= 100U) {
                    target_store.erase(target_store.begin());
                }
                target_store.push_back(ep);
            }
            if (!msg.seed) {
                if (auto sit = seeder_store_.find(msg.target_or_info_hash);
                    sit != seeder_store_.end()) {
                    std::erase(sit->second, ep);
                }
            }
        }
        (void)SendPacket(KrpcCodec::BuildPingResponse(msg.transaction_id, table_.SelfId(), from),
                         from);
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

    if (msg.external_ip.has_value()) {
        ReportExternalIpVote(from.ip, *msg.external_ip);
    }
    const auto ins = (!msg.read_only && from.ip.IsV6() == is_ipv6_)
                         ? table_.InsertOrUpdate(msg.sender_id, from, now)
                         : RoutingTable::InsertResult{};
    if (ins.outcome == RoutingTable::InsertOutcome::NeedPingEvict &&
        ins.evict_candidate.has_value()) {
        Ping(ins.evict_candidate->ep);
    }

    for (const auto& n : msg.nodes) {
        if (n.ep.ip.IsV6() == is_ipv6_) {
            (void)table_.InsertOrUpdate(n.id, n.ep, now);
        }
    }

    if (pq.lookup_id != 0ULL) {
        if (auto lit = active_lookups_.find(pq.lookup_id); lit != active_lookups_.end()) {
            LookupState& lookup = lit->second;
            if (lookup.in_flight > 0U) {
                --lookup.in_flight;
            }
            if (!msg.peers.empty() && lookup.callback) {
                lookup.callback(lookup.info_hash, msg.peers);
            }
            if (msg.bf_seeders.has_value() || msg.bf_peers.has_value()) {
                if (msg.bf_seeders.has_value()) {
                    lookup.bf_seeders.Merge(DhtBloomFilter(*msg.bf_seeders));
                }
                if (msg.bf_peers.has_value()) {
                    lookup.bf_peers.Merge(DhtBloomFilter(*msg.bf_peers));
                }
                lookup.has_scrape = true;
                if (on_scrape_) {
                    on_scrape_(lookup.info_hash, lookup.bf_seeders.EstimateCount(),
                               lookup.bf_peers.EstimateCount());
                }
            }
            if (!lookup.is_bootstrap && lookup.announce && lookup.announce_port > 0U &&
                !msg.token.empty()) {
                const std::string tx = NextTxId();
                const auto apkt = KrpcCodec::BuildAnnouncePeerQuery(
                    tx, table_.SelfId(), lookup.info_hash, lookup.announce_port, msg.token, false,
                    !is_ipv6_, is_ipv6_, lookup.is_seed);
                (void)SendPacket(apkt, from);
            }
            for (const auto& n : msg.nodes) {
                if (n.ep.ip.IsV6() == is_ipv6_ && !lookup.queried_eps.contains(n.ep)) {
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

    std::vector<std::uint64_t> timed_out_lookups;
    for (auto it = pending_queries_.begin(); it != pending_queries_.end();) {
        if (now - it->second.sent_at >= std::chrono::seconds(4)) {
            if (it->second.expected_node_id.has_value()) {
                table_.MarkFailed(*it->second.expected_node_id);
            }
            if (it->second.lookup_id != 0ULL) {
                timed_out_lookups.push_back(it->second.lookup_id);
            }
            it = pending_queries_.erase(it);
        } else {
            ++it;
        }
    }

    for (std::uint64_t lid : timed_out_lookups) {
        if (auto lit = active_lookups_.find(lid); lit != active_lookups_.end()) {
            if (lit->second.in_flight > 0U) {
                --lit->second.in_flight;
            }
            AdvanceLookup(lit->second);
        }
    }

    for (auto it = active_lookups_.begin(); it != active_lookups_.end();) {
        if (now - it->second.started_at >= std::chrono::seconds(30) ||
            (it->second.in_flight == 0U && active_lookups_.size() > 64U)) {
            it = active_lookups_.erase(it);
        } else {
            ++it;
        }
    }

    const auto refresh_interval =
        (table_.Size() < 64U) ? std::chrono::seconds(10) : std::chrono::seconds(60);
    if (now - last_bucket_refresh_ >= refresh_interval && table_.Size() > 0U) {
        last_bucket_refresh_ = now;
        const auto stale = table_.StaleBucketIndices(now);
        if (!stale.empty()) {
            StartFindNodeLookup(table_.RandomIdInBucket(stale.front()));
        } else if (table_.Size() < 64U) {
            NodeId rand_target{};
            (void)FillRandomBytes(rand_target);
            StartFindNodeLookup(rand_target);
        }
    }
}

} // namespace harbour
