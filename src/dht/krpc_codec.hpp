#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "dht/routing_table.hpp"
#include "platform/endpoint.hpp"

namespace harbour {

enum class KrpcType { Query, Response, Error };

struct DhtNodeInfo {
    NodeId id{};
    Endpoint ep;
};

struct KrpcMessage {
    KrpcType type{KrpcType::Query};
    std::string transaction_id;
    std::string method;
    NodeId sender_id{};
    NodeId target_or_info_hash{};
    std::uint16_t announce_port{0};
    bool implied_port{false};
    std::string token;
    std::vector<Endpoint> peers;
    std::vector<DhtNodeInfo> nodes;
    bool has_want{false};
    bool want_v4{false};
    bool want_v6{false};
    bool scrape{false};
    bool seed{false};
    bool read_only{false};
    std::optional<IpAddress> external_ip;
    std::optional<std::array<std::byte, 256>> bf_seeders;
    std::optional<std::array<std::byte, 256>> bf_peers;
    std::int64_t error_code{0};
    std::string error_message;
};

class KrpcCodec {
public:
    [[nodiscard]] static std::vector<std::byte> BuildPingQuery(std::string_view tx_id,
                                                               const NodeId& self_id,
                                                               bool read_only = false);
    [[nodiscard]] static std::vector<std::byte>
    BuildFindNodeQuery(std::string_view tx_id, const NodeId& self_id, const NodeId& target,
                       bool want_v4 = true, bool want_v6 = true, bool read_only = false);
    [[nodiscard]] static std::vector<std::byte>
    BuildGetPeersQuery(std::string_view tx_id, const NodeId& self_id, const NodeId& info_hash,
                       bool want_v4 = true, bool want_v6 = true, bool scrape = false,
                       bool read_only = false);
    [[nodiscard]] static std::vector<std::byte>
    BuildAnnouncePeerQuery(std::string_view tx_id, const NodeId& self_id, const NodeId& info_hash,
                           std::uint16_t port, std::string_view token, bool implied_port = false,
                           bool want_v4 = true, bool want_v6 = true, bool seed = false,
                           bool read_only = false);

    [[nodiscard]] static std::vector<std::byte>
    BuildPingResponse(std::string_view tx_id, const NodeId& self_id,
                      std::optional<Endpoint> external_ep = std::nullopt);
    [[nodiscard]] static std::vector<std::byte>
    BuildFindNodeResponse(std::string_view tx_id, const NodeId& self_id,
                          std::span<const DhtNodeInfo> nodes, bool include_v4 = true,
                          bool include_v6 = true,
                          std::optional<Endpoint> external_ep = std::nullopt);
    [[nodiscard]] static std::vector<std::byte>
    BuildGetPeersResponse(std::string_view tx_id, const NodeId& self_id, std::string_view token,
                          std::span<const Endpoint> peers, std::span<const DhtNodeInfo> nodes,
                          bool include_v4 = true, bool include_v6 = true,
                          std::optional<Endpoint> external_ep = std::nullopt,
                          std::optional<std::array<std::byte, 256>> bf_seeders = std::nullopt,
                          std::optional<std::array<std::byte, 256>> bf_peers = std::nullopt);
    [[nodiscard]] static std::vector<std::byte>
    BuildErrorResponse(std::string_view tx_id, std::int64_t code, std::string_view msg);

    [[nodiscard]] static Result<KrpcMessage> Parse(std::span<const std::byte> data);
};

} // namespace harbour
