#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "crypto/error.hpp"
#include "dht/dht_security.hpp"
#include "dht/krpc_codec.hpp"
#include "dht/routing_table.hpp"
#include "platform/endpoint.hpp"
#include "platform/socket.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct DhtPersistedState {
    NodeId self_id{};
    std::vector<DhtNodeInfo> nodes;
};

class DhtNode {
public:
    using PeerCallback = std::function<void(const InfoHash&, std::span<const Endpoint>)>;
    using ScrapeCallback =
        std::function<void(const InfoHash&, std::uint32_t seeders, std::uint32_t leechers)>;
    using SendCallback = std::function<bool(std::span<const std::byte>, const Endpoint&)>;

    [[nodiscard]] static Result<std::unique_ptr<DhtNode>>
    Create(const Endpoint& bind_ep, PeerCallback on_peers,
           std::optional<NodeId> self_id = std::nullopt);
    [[nodiscard]] static std::unique_ptr<DhtNode>
    CreateShared(const Endpoint& local_ep, SendCallback send_fn, PeerCallback on_peers,
                 std::optional<NodeId> self_id = std::nullopt);

    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept {
        return socket_.NativeHandle();
    }
    [[nodiscard]] Endpoint LocalEndpoint() const noexcept { return local_ep_; }
    [[nodiscard]] bool IsIpv6() const noexcept { return is_ipv6_; }
    [[nodiscard]] const NodeId& SelfId() const noexcept { return table_.SelfId(); }
    [[nodiscard]] std::size_t RoutingTableSize() const noexcept { return table_.Size(); }

    void SetSiblingNode(const DhtNode* sibling) noexcept { sibling_ = sibling; }
    [[nodiscard]] std::vector<DhtNodeInfo> FindClosestNodes(const NodeId& target,
                                                            std::size_t count = 8U) const;
    [[nodiscard]] std::vector<Endpoint> FindStoredPeers(const InfoHash& info_hash) const;

    void LoadSeedNodes(std::span<const DhtNodeInfo> nodes);
    [[nodiscard]] std::vector<DhtNodeInfo> ExportContacts(std::size_t max_nodes = 256U) const;
    [[nodiscard]] std::vector<std::byte>
    EncodeState(std::span<const DhtNodeInfo> extra_nodes = {}) const;
    [[nodiscard]] static Result<DhtPersistedState> DecodeState(std::span<const std::byte> data);

    void BootstrapDefaults();
    void BootstrapFrom(std::span<const Endpoint> seeds);
    void Ping(const Endpoint& ep);
    void StartGetPeersLookup(const InfoHash& info_hash, std::uint16_t announce_port = 0,
                             bool announce_when_found = false, PeerCallback override_cb = {},
                             bool is_seed = false);
    void SetScrapeCallback(ScrapeCallback cb) { on_scrape_ = std::move(cb); }
    void ReportExternalIpVote(const IpAddress& reporter_ip, const IpAddress& observed_ip);

    void OnReadable();
    void HandleDatagram(std::span<const std::byte> data, const Endpoint& from);
    void OnTick(std::chrono::steady_clock::time_point now);

private:
    struct PendingQuery {
        std::string method;
        NodeId target{};
        Endpoint ep;
        std::optional<NodeId> expected_node_id;
        std::uint64_t lookup_id{0};
        std::chrono::steady_clock::time_point sent_at;
    };

    struct LookupState {
        std::uint64_t id{0};
        InfoHash info_hash{};
        std::uint16_t announce_port{0};
        bool announce{false};
        bool is_bootstrap{false};
        bool is_seed{false};
        bool has_scrape{false};
        std::size_t in_flight{0};
        PeerCallback callback;
        DhtBloomFilter bf_seeders;
        DhtBloomFilter bf_peers;
        std::set<Endpoint> queried_eps;
        std::vector<DhtNodeInfo> candidates;
        std::chrono::steady_clock::time_point started_at;
    };

    DhtNode(NativeSocket socket, Endpoint local_ep, NodeId self_id, PeerCallback on_peers,
            SendCallback send_fn = {});
    bool SendPacket(std::span<const std::byte> data, const Endpoint& ep);

    [[nodiscard]] std::string NextTxId();
    [[nodiscard]] std::string ComputeToken(const IpAddress& ip,
                                           const std::array<std::byte, 16>& secret) const;
    [[nodiscard]] bool VerifyToken(const IpAddress& ip, std::string_view token) const;
    void HandleQuery(const KrpcMessage& msg, const Endpoint& from);
    void HandleResponse(const KrpcMessage& msg, const Endpoint& from);
    void StartFindNodeLookup(const NodeId& target, std::span<const Endpoint> extra_seeds = {});
    void AdvanceLookup(LookupState& lookup);

    NativeSocket socket_;
    Endpoint local_ep_;
    bool is_ipv6_{false};
    const DhtNode* sibling_{nullptr};
    RoutingTable table_;
    ExternalIpVoter ip_voter_{3U};
    PeerCallback on_peers_;
    ScrapeCallback on_scrape_;
    SendCallback send_fn_;

    std::uint32_t tx_seq_{1};
    std::uint64_t next_lookup_id_{1};
    std::array<std::byte, 16> secret_cur_{};
    std::array<std::byte, 16> secret_prev_{};
    std::chrono::steady_clock::time_point last_secret_rotate_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point last_bucket_refresh_{std::chrono::steady_clock::now()};

    std::unordered_map<std::string, PendingQuery> pending_queries_;
    std::unordered_map<std::uint64_t, LookupState> active_lookups_;
    std::map<InfoHash, std::vector<Endpoint>> peer_store_;
    std::map<InfoHash, std::vector<Endpoint>> seeder_store_;
};

} // namespace harbour
