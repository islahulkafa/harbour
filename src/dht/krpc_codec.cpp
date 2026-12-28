#include "dht/krpc_codec.hpp"

#include <cstring>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

[[nodiscard]] HarbourIpAddr ToFfiIp(const IpAddress& ip) noexcept {
    HarbourIpAddr out{};
    if (ip.IsV4()) {
        out.is_v6 = false;
        const auto& v4 = ip.AsV4();
        std::memcpy(out.bytes, v4.data(), 4U);
    } else {
        out.is_v6 = true;
        const auto& v6 = ip.AsV6();
        std::memcpy(out.bytes, v6.data(), 16U);
    }
    return out;
}

[[nodiscard]] IpAddress FromFfiIp(const HarbourIpAddr& ip) noexcept {
    if (ip.is_v6) {
        IpAddress::V6Bytes v6{};
        std::memcpy(v6.data(), ip.bytes, 16U);
        return IpAddress(v6);
    }
    IpAddress::V4Bytes v4{ip.bytes[0], ip.bytes[1], ip.bytes[2], ip.bytes[3]};
    return IpAddress(v4);
}

[[nodiscard]] HarbourEndpoint ToFfiEp(const Endpoint& ep) noexcept {
    return HarbourEndpoint{.ip = ToFfiIp(ep.ip), .port = ep.port};
}

[[nodiscard]] std::vector<HarbourDhtNodeInfo> ToFfiNodes(std::span<const DhtNodeInfo> nodes) {
    std::vector<HarbourDhtNodeInfo> out;
    out.reserve(nodes.size());
    for (const auto& n : nodes) {
        HarbourDhtNodeInfo fn{};
        std::memcpy(fn.id, n.id.data(), 20U);
        fn.ep = ToFfiEp(n.ep);
        out.push_back(fn);
    }
    return out;
}

[[nodiscard]] std::vector<HarbourEndpoint> ToFfiPeers(std::span<const Endpoint> peers) {
    std::vector<HarbourEndpoint> out;
    out.reserve(peers.size());
    for (const auto& ep : peers) {
        out.push_back(ToFfiEp(ep));
    }
    return out;
}

} // namespace

std::vector<std::byte> KrpcCodec::BuildPingQuery(std::string_view tx_id, const NodeId& self_id,
                                                 bool read_only) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    if (harbour_rs_krpc_build_ping_query(
            tx, tx_id.size(), reinterpret_cast<const std::uint8_t*>(self_id.data()),
            read_only, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildFindNodeQuery(std::string_view tx_id, const NodeId& self_id,
                                                     const NodeId& target, bool want_v4,
                                                     bool want_v6, bool read_only) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    if (harbour_rs_krpc_build_find_node_query(
            tx, tx_id.size(),
            reinterpret_cast<const std::uint8_t*>(self_id.data()),
            reinterpret_cast<const std::uint8_t*>(target.data()),
            want_v4, want_v6, read_only, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildGetPeersQuery(std::string_view tx_id, const NodeId& self_id,
                                                     const NodeId& info_hash, bool want_v4,
                                                     bool want_v6, bool scrape, bool read_only) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    if (harbour_rs_krpc_build_get_peers_query(
            tx, tx_id.size(),
            reinterpret_cast<const std::uint8_t*>(self_id.data()),
            reinterpret_cast<const std::uint8_t*>(info_hash.data()),
            want_v4, want_v6, scrape, read_only, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildAnnouncePeerQuery(
    std::string_view tx_id, const NodeId& self_id, const NodeId& info_hash, std::uint16_t port,
    std::string_view token, bool implied_port, bool want_v4, bool want_v6, bool seed,
    bool read_only) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    const auto* tok = token.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(token.data());
    if (harbour_rs_krpc_build_announce_peer_query(
            tx, tx_id.size(),
            reinterpret_cast<const std::uint8_t*>(self_id.data()),
            reinterpret_cast<const std::uint8_t*>(info_hash.data()),
            port, tok, token.size(), implied_port, want_v4, want_v6, seed, read_only,
            &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildPingResponse(std::string_view tx_id, const NodeId& self_id,
                                                    std::optional<Endpoint> external_ep) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    HarbourEndpoint ext{};
    const HarbourEndpoint* ext_ptr = nullptr;
    if (external_ep.has_value()) {
        ext = ToFfiEp(*external_ep);
        ext_ptr = &ext;
    }
    if (harbour_rs_krpc_build_ping_response(
            tx, tx_id.size(), reinterpret_cast<const std::uint8_t*>(self_id.data()),
            ext_ptr, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildFindNodeResponse(std::string_view tx_id,
                                                        const NodeId& self_id,
                                                        std::span<const DhtNodeInfo> nodes,
                                                        bool include_v4, bool include_v6,
                                                        std::optional<Endpoint> external_ep) {
    const auto ffi_nodes = ToFfiNodes(nodes);
    HarbourEndpoint ext{};
    const HarbourEndpoint* ext_ptr = nullptr;
    if (external_ep.has_value()) {
        ext = ToFfiEp(*external_ep);
        ext_ptr = &ext;
    }
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    if (harbour_rs_krpc_build_find_node_response(
            tx, tx_id.size(), reinterpret_cast<const std::uint8_t*>(self_id.data()),
            ffi_nodes.empty() ? nullptr : ffi_nodes.data(), ffi_nodes.size(),
            include_v4, include_v6, ext_ptr, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildGetPeersResponse(
    std::string_view tx_id, const NodeId& self_id, std::string_view token,
    std::span<const Endpoint> peers, std::span<const DhtNodeInfo> nodes, bool include_v4,
    bool include_v6, std::optional<Endpoint> external_ep,
    std::optional<std::array<std::byte, 256>> bf_seeders,
    std::optional<std::array<std::byte, 256>> bf_peers) {
    const auto ffi_peers = ToFfiPeers(peers);
    const auto ffi_nodes = ToFfiNodes(nodes);
    HarbourEndpoint ext{};
    const HarbourEndpoint* ext_ptr = nullptr;
    if (external_ep.has_value()) {
        ext = ToFfiEp(*external_ep);
        ext_ptr = &ext;
    }
    const auto* bf_s = bf_seeders.has_value()
                           ? reinterpret_cast<const std::uint8_t*>(bf_seeders->data())
                           : nullptr;
    const auto* bf_p =
        bf_peers.has_value() ? reinterpret_cast<const std::uint8_t*>(bf_peers->data()) : nullptr;

    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    const auto* tok = token.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(token.data());
    if (harbour_rs_krpc_build_get_peers_response(
            tx, tx_id.size(), reinterpret_cast<const std::uint8_t*>(self_id.data()),
            tok, token.size(),
            ffi_peers.empty() ? nullptr : ffi_peers.data(), ffi_peers.size(),
            ffi_nodes.empty() ? nullptr : ffi_nodes.data(), ffi_nodes.size(),
            include_v4, include_v6, ext_ptr, bf_s, bf_p, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::byte> KrpcCodec::BuildErrorResponse(std::string_view tx_id, std::int64_t code,
                                                     std::string_view msg) {
    ffi::ScopedFfiBytes out;
    const auto* tx = tx_id.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(tx_id.data());
    const auto* m = msg.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(msg.data());
    if (harbour_rs_krpc_build_error_response(tx, tx_id.size(), code, m, msg.size(), &out.raw) !=
        HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<KrpcMessage> KrpcCodec::Parse(std::span<const std::byte> data) {
    ffi::ScopedKrpcMessage raw;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    const auto status = harbour_rs_krpc_parse(ptr, data.size(), &raw.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }

    KrpcMessage msg;
    msg.type = static_cast<KrpcType>(raw.raw.type);
    msg.transaction_id = ffi::FfiBytesToString(raw.raw.transaction_id);
    msg.method = ffi::FfiBytesToString(raw.raw.method);
    std::memcpy(msg.sender_id.data(), raw.raw.sender_id, 20U);
    std::memcpy(msg.target_or_info_hash.data(), raw.raw.target_or_info_hash, 20U);
    msg.announce_port = raw.raw.announce_port;
    msg.implied_port = raw.raw.implied_port;
    msg.token = ffi::FfiBytesToString(raw.raw.token);
    msg.has_want = raw.raw.has_want;
    msg.want_v4 = raw.raw.want_v4;
    msg.want_v6 = raw.raw.want_v6;
    msg.scrape = raw.raw.scrape;
    msg.seed = raw.raw.seed;
    msg.read_only = raw.raw.read_only;
    if (raw.raw.has_external_ip) {
        msg.external_ip = FromFfiIp(raw.raw.external_ip);
    }
    if (raw.raw.has_bf_seeders) {
        std::array<std::byte, 256> bf{};
        std::memcpy(bf.data(), raw.raw.bf_seeders, 256U);
        msg.bf_seeders = bf;
    }
    if (raw.raw.has_bf_peers) {
        std::array<std::byte, 256> bf{};
        std::memcpy(bf.data(), raw.raw.bf_peers, 256U);
        msg.bf_peers = bf;
    }
    msg.peers.reserve(raw.raw.peers_len);
    for (std::size_t i = 0; i < raw.raw.peers_len; ++i) {
        msg.peers.push_back(Endpoint{FromFfiIp(raw.raw.peers[i].ip), raw.raw.peers[i].port});
    }
    msg.nodes.reserve(raw.raw.nodes_len);
    for (std::size_t i = 0; i < raw.raw.nodes_len; ++i) {
        DhtNodeInfo info;
        std::memcpy(info.id.data(), raw.raw.nodes[i].id, 20U);
        info.ep = Endpoint{FromFfiIp(raw.raw.nodes[i].ep.ip), raw.raw.nodes[i].ep.port};
        msg.nodes.push_back(info);
    }
    msg.error_code = raw.raw.error_code;
    msg.error_message = ffi::FfiBytesToString(raw.raw.error_message);
    return msg;
}

} // namespace harbour
