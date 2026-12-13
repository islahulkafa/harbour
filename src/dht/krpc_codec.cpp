#include "dht/krpc_codec.hpp"

#include <cstring>

#include "bencode/bencode.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string IdToStr(const NodeId& id) {
    return std::string(reinterpret_cast<const char*>(id.data()), 20U);
}

[[nodiscard]] bool ReadId(const BencodeDict& dict, std::string_view key, NodeId& out) {
    const auto it = dict.find(key);
    if (it == dict.end() || !it->second.IsBytes() || it->second.AsBytes()->size() != 20U) {
        return false;
    }
    std::memcpy(out.data(), it->second.AsBytes()->data(), 20U);
    return true;
}

[[nodiscard]] std::string EncodeCompactNodes(std::span<const DhtNodeInfo> nodes) {
    std::string out;
    out.reserve(nodes.size() * 26U);
    for (const auto& n : nodes) {
        if (!n.ep.ip.IsV4())
            continue;
        out.append(reinterpret_cast<const char*>(n.id.data()), 20U);
        const auto& v4 = n.ep.ip.AsV4();
        out.push_back(static_cast<char>(v4[0]));
        out.push_back(static_cast<char>(v4[1]));
        out.push_back(static_cast<char>(v4[2]));
        out.push_back(static_cast<char>(v4[3]));
        out.push_back(static_cast<char>((n.ep.port >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(n.ep.port & 0xFFU));
    }
    return out;
}

[[nodiscard]] std::string EncodeCompactNodes6(std::span<const DhtNodeInfo> nodes) {
    std::string out;
    out.reserve(nodes.size() * 38U);
    for (const auto& n : nodes) {
        if (!n.ep.ip.IsV6())
            continue;
        out.append(reinterpret_cast<const char*>(n.id.data()), 20U);
        const auto& v6 = n.ep.ip.AsV6();
        out.append(reinterpret_cast<const char*>(v6.data()), 16U);
        out.push_back(static_cast<char>((n.ep.port >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(n.ep.port & 0xFFU));
    }
    return out;
}

void DecodeCompactNodes(std::string_view raw, std::vector<DhtNodeInfo>& out) {
    for (std::size_t i = 0; i + 26U <= raw.size(); i += 26U) {
        DhtNodeInfo info;
        std::memcpy(info.id.data(), raw.data() + i, 20U);
        IpAddress::V4Bytes ip{
            static_cast<std::uint8_t>(raw[i + 20U]), static_cast<std::uint8_t>(raw[i + 21U]),
            static_cast<std::uint8_t>(raw[i + 22U]), static_cast<std::uint8_t>(raw[i + 23U])};
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 24U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 25U])));
        if (port != 0U) {
            info.ep = Endpoint{IpAddress(ip), port};
            out.push_back(info);
        }
    }
}

void DecodeCompactNodes6(std::string_view raw, std::vector<DhtNodeInfo>& out) {
    for (std::size_t i = 0; i + 38U <= raw.size(); i += 38U) {
        DhtNodeInfo info;
        std::memcpy(info.id.data(), raw.data() + i, 20U);
        IpAddress::V6Bytes ip{};
        std::memcpy(ip.data(), raw.data() + i + 20U, 16U);
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 36U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 37U])));
        if (port != 0U) {
            info.ep = Endpoint{IpAddress(ip), port};
            out.push_back(info);
        }
    }
}

[[nodiscard]] std::string EncodeCompactEndpoint(const Endpoint& ep) {
    if (ep.ip.IsV4()) {
        std::string out(6, '\0');
        const auto& v4 = ep.ip.AsV4();
        out[0] = static_cast<char>(v4[0]);
        out[1] = static_cast<char>(v4[1]);
        out[2] = static_cast<char>(v4[2]);
        out[3] = static_cast<char>(v4[3]);
        out[4] = static_cast<char>((ep.port >> 8U) & 0xFFU);
        out[5] = static_cast<char>(ep.port & 0xFFU);
        return out;
    }
    std::string out(18, '\0');
    const auto& v6 = ep.ip.AsV6();
    std::memcpy(out.data(), v6.data(), 16U);
    out[16] = static_cast<char>((ep.port >> 8U) & 0xFFU);
    out[17] = static_cast<char>(ep.port & 0xFFU);
    return out;
}

[[nodiscard]] std::optional<IpAddress> DecodeCompactIp(std::string_view raw) noexcept {
    if (raw.size() == 6U || raw.size() == 4U) {
        IpAddress::V4Bytes ip{static_cast<std::uint8_t>(raw[0]), static_cast<std::uint8_t>(raw[1]),
                              static_cast<std::uint8_t>(raw[2]), static_cast<std::uint8_t>(raw[3])};
        return IpAddress(ip);
    }
    if (raw.size() == 18U || raw.size() == 16U) {
        IpAddress::V6Bytes ip{};
        std::memcpy(ip.data(), raw.data(), 16U);
        return IpAddress(ip);
    }
    return std::nullopt;
}

} // namespace

std::vector<std::byte> KrpcCodec::BuildPingQuery(std::string_view tx_id, const NodeId& self_id,
                                                 bool read_only) {
    BencodeDict a;
    a.emplace("id", BencodeValue{IdToStr(self_id)});
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("q")});
    root.emplace("q", BencodeValue{std::string("ping")});
    root.emplace("a", BencodeValue{std::move(a)});
    if (read_only) {
        root.emplace("ro", BencodeValue{std::int64_t{1}});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildFindNodeQuery(std::string_view tx_id, const NodeId& self_id,
                                                     const NodeId& target, bool want_v4,
                                                     bool want_v6, bool read_only) {
    BencodeDict a;
    a.emplace("id", BencodeValue{IdToStr(self_id)});
    a.emplace("target", BencodeValue{IdToStr(target)});
    BencodeList want;
    if (want_v4) {
        want.emplace_back(std::string("n4"));
    }
    if (want_v6) {
        want.emplace_back(std::string("n6"));
    }
    if (!want.empty()) {
        a.emplace("want", BencodeValue{std::move(want)});
    }
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("q")});
    root.emplace("q", BencodeValue{std::string("find_node")});
    root.emplace("a", BencodeValue{std::move(a)});
    if (read_only) {
        root.emplace("ro", BencodeValue{std::int64_t{1}});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildGetPeersQuery(std::string_view tx_id, const NodeId& self_id,
                                                     const NodeId& info_hash, bool want_v4,
                                                     bool want_v6, bool scrape, bool read_only) {
    BencodeDict a;
    a.emplace("id", BencodeValue{IdToStr(self_id)});
    a.emplace("info_hash", BencodeValue{IdToStr(info_hash)});
    if (scrape) {
        a.emplace("scrape", BencodeValue{std::int64_t{1}});
    }
    BencodeList want;
    if (want_v4) {
        want.emplace_back(std::string("n4"));
    }
    if (want_v6) {
        want.emplace_back(std::string("n6"));
    }
    if (!want.empty()) {
        a.emplace("want", BencodeValue{std::move(want)});
    }
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("q")});
    root.emplace("q", BencodeValue{std::string("get_peers")});
    root.emplace("a", BencodeValue{std::move(a)});
    if (read_only) {
        root.emplace("ro", BencodeValue{std::int64_t{1}});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildAnnouncePeerQuery(
    std::string_view tx_id, const NodeId& self_id, const NodeId& info_hash, std::uint16_t port,
    std::string_view token, bool implied_port, bool want_v4, bool want_v6, bool seed,
    bool read_only) {
    BencodeDict a;
    a.emplace("id", BencodeValue{IdToStr(self_id)});
    a.emplace("info_hash", BencodeValue{IdToStr(info_hash)});
    BencodeList want;
    if (want_v4) {
        want.emplace_back(std::string("n4"));
    }
    if (want_v6) {
        want.emplace_back(std::string("n6"));
    }
    if (!want.empty()) {
        a.emplace("want", BencodeValue{std::move(want)});
    }
    a.emplace("port", BencodeValue{static_cast<std::int64_t>(port)});
    a.emplace("token", BencodeValue{std::string(token)});
    if (implied_port) {
        a.emplace("implied_port", BencodeValue{std::int64_t{1}});
    }
    if (seed) {
        a.emplace("seed", BencodeValue{std::int64_t{1}});
    }
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("q")});
    root.emplace("q", BencodeValue{std::string("announce_peer")});
    root.emplace("a", BencodeValue{std::move(a)});
    if (read_only) {
        root.emplace("ro", BencodeValue{std::int64_t{1}});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildPingResponse(std::string_view tx_id, const NodeId& self_id,
                                                    std::optional<Endpoint> external_ep) {
    BencodeDict r;
    r.emplace("id", BencodeValue{IdToStr(self_id)});
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("r")});
    root.emplace("r", BencodeValue{std::move(r)});
    if (external_ep.has_value()) {
        root.emplace("ip", BencodeValue{EncodeCompactEndpoint(*external_ep)});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildFindNodeResponse(std::string_view tx_id,
                                                        const NodeId& self_id,
                                                        std::span<const DhtNodeInfo> nodes,
                                                        bool include_v4, bool include_v6,
                                                        std::optional<Endpoint> external_ep) {
    BencodeDict r;
    r.emplace("id", BencodeValue{IdToStr(self_id)});
    const auto n4 = include_v4 ? EncodeCompactNodes(nodes) : std::string{};
    const auto n6 = include_v6 ? EncodeCompactNodes6(nodes) : std::string{};
    if (include_v4 && (!n4.empty() || n6.empty())) {
        r.emplace("nodes", BencodeValue{n4});
    }
    if (include_v6 && !n6.empty()) {
        r.emplace("nodes6", BencodeValue{n6});
    }
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("r")});
    root.emplace("r", BencodeValue{std::move(r)});
    if (external_ep.has_value()) {
        root.emplace("ip", BencodeValue{EncodeCompactEndpoint(*external_ep)});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildGetPeersResponse(
    std::string_view tx_id, const NodeId& self_id, std::string_view token,
    std::span<const Endpoint> peers, std::span<const DhtNodeInfo> nodes, bool include_v4,
    bool include_v6, std::optional<Endpoint> external_ep,
    std::optional<std::array<std::byte, 256>> bf_seeders,
    std::optional<std::array<std::byte, 256>> bf_peers) {
    BencodeDict r;
    r.emplace("id", BencodeValue{IdToStr(self_id)});
    r.emplace("token", BencodeValue{std::string(token)});
    if (bf_seeders.has_value()) {
        r.emplace("BFsd", BencodeValue{std::string(
                              reinterpret_cast<const char*>(bf_seeders->data()), 256U)});
    }
    if (bf_peers.has_value()) {
        r.emplace("BFpe", BencodeValue{std::string(
                              reinterpret_cast<const char*>(bf_peers->data()), 256U)});
    }
    BencodeList vals;
    for (const auto& ep : peers) {
        if (ep.ip.IsV4() && include_v4) {
            vals.emplace_back(EncodeCompactEndpoint(ep));
        } else if (ep.ip.IsV6() && include_v6) {
            vals.emplace_back(EncodeCompactEndpoint(ep));
        }
    }
    if (!vals.empty()) {
        r.emplace("values", BencodeValue{std::move(vals)});
    }
    if (!nodes.empty() || vals.empty()) {
        const auto n4 = include_v4 ? EncodeCompactNodes(nodes) : std::string{};
        const auto n6 = include_v6 ? EncodeCompactNodes6(nodes) : std::string{};
        if (include_v4 && (!n4.empty() || (n6.empty() && vals.empty()))) {
            r.emplace("nodes", BencodeValue{n4});
        }
        if (include_v6 && !n6.empty()) {
            r.emplace("nodes6", BencodeValue{n6});
        }
    }
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("r")});
    root.emplace("r", BencodeValue{std::move(r)});
    if (external_ep.has_value()) {
        root.emplace("ip", BencodeValue{EncodeCompactEndpoint(*external_ep)});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

std::vector<std::byte> KrpcCodec::BuildErrorResponse(std::string_view tx_id, std::int64_t code,
                                                     std::string_view msg) {
    BencodeList err;
    err.emplace_back(code);
    err.emplace_back(std::string(msg));
    BencodeDict root;
    root.emplace("t", BencodeValue{std::string(tx_id)});
    root.emplace("y", BencodeValue{std::string("e")});
    root.emplace("e", BencodeValue{std::move(err)});
    return EncodeBencode(BencodeValue{std::move(root)});
}

Result<KrpcMessage> KrpcCodec::Parse(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* root = decoded->AsDict();
    if (root == nullptr) {
        return MakeError(ErrorCode::ParseError, "KRPC packet is not a dictionary");
    }

    const auto t_it = root->find("t");
    const auto y_it = root->find("y");
    if (t_it == root->end() || !t_it->second.IsBytes() || y_it == root->end() ||
        !y_it->second.IsBytes()) {
        return MakeError(ErrorCode::ParseError, "KRPC packet missing 't' or 'y'");
    }

    KrpcMessage msg;
    msg.transaction_id = *t_it->second.AsBytes();
    if (const auto ro_it = root->find("ro"); ro_it != root->end() && ro_it->second.IsInt()) {
        msg.read_only = (*ro_it->second.AsInt() != 0);
    }
    if (const auto ip_it = root->find("ip"); ip_it != root->end() && ip_it->second.IsBytes()) {
        msg.external_ip = DecodeCompactIp(*ip_it->second.AsBytes());
    }
    const std::string& y = *y_it->second.AsBytes();

    if (y == "q") {
        msg.type = KrpcType::Query;
        const auto q_it = root->find("q");
        const auto a_it = root->find("a");
        if (q_it == root->end() || !q_it->second.IsBytes() || a_it == root->end() ||
            !a_it->second.IsDict()) {
            return MakeError(ErrorCode::ParseError, "KRPC query missing 'q' or 'a'");
        }
        msg.method = *q_it->second.AsBytes();
        const auto& a = *a_it->second.AsDict();
        if (!ReadId(a, "id", msg.sender_id)) {
            return MakeError(ErrorCode::ParseError, "KRPC query missing 20-byte sender id");
        }
        (void)ReadId(a, "target", msg.target_or_info_hash);
        (void)ReadId(a, "info_hash", msg.target_or_info_hash);
        if (const auto it = a.find("port"); it != a.end() && it->second.IsInt()) {
            const auto p = *it->second.AsInt();
            if (p > 0 && p <= 65535)
                msg.announce_port = static_cast<std::uint16_t>(p);
        }
        if (const auto it = a.find("implied_port"); it != a.end() && it->second.IsInt()) {
            msg.implied_port = (*it->second.AsInt() != 0);
        }
        if (const auto it = a.find("scrape"); it != a.end() && it->second.IsInt()) {
            msg.scrape = (*it->second.AsInt() != 0);
        }
        if (const auto it = a.find("seed"); it != a.end() && it->second.IsInt()) {
            msg.seed = (*it->second.AsInt() != 0);
        }
        if (const auto it = a.find("token"); it != a.end() && it->second.IsBytes()) {
            msg.token = *it->second.AsBytes();
        }
        if (const auto it = a.find("want"); it != a.end() && it->second.IsList()) {
            msg.has_want = true;
            for (const auto& w : *it->second.AsList()) {
                if (const auto* s = w.AsBytes()) {
                    if (*s == "n4") {
                        msg.want_v4 = true;
                    } else if (*s == "n6") {
                        msg.want_v6 = true;
                    }
                }
            }
        }
        return msg;
    }

    if (y == "r") {
        msg.type = KrpcType::Response;
        const auto r_it = root->find("r");
        if (r_it == root->end() || !r_it->second.IsDict()) {
            return MakeError(ErrorCode::ParseError, "KRPC response missing 'r'");
        }
        const auto& r = *r_it->second.AsDict();
        if (!ReadId(r, "id", msg.sender_id)) {
            return MakeError(ErrorCode::ParseError, "KRPC response missing 20-byte id");
        }
        if (const auto it = r.find("token"); it != r.end() && it->second.IsBytes()) {
            msg.token = *it->second.AsBytes();
        }
        if (const auto it = r.find("nodes"); it != r.end() && it->second.IsBytes()) {
            DecodeCompactNodes(*it->second.AsBytes(), msg.nodes);
        }
        if (const auto it = r.find("nodes6"); it != r.end() && it->second.IsBytes()) {
            DecodeCompactNodes6(*it->second.AsBytes(), msg.nodes);
        }
        if (const auto it = r.find("BFsd");
            it != r.end() && it->second.IsBytes() && it->second.AsBytes()->size() == 256U) {
            std::array<std::byte, 256> bf{};
            std::memcpy(bf.data(), it->second.AsBytes()->data(), 256U);
            msg.bf_seeders = bf;
        }
        if (const auto it = r.find("BFpe");
            it != r.end() && it->second.IsBytes() && it->second.AsBytes()->size() == 256U) {
            std::array<std::byte, 256> bf{};
            std::memcpy(bf.data(), it->second.AsBytes()->data(), 256U);
            msg.bf_peers = bf;
        }
        if (const auto it = r.find("values"); it != r.end() && it->second.IsList()) {
            for (const auto& v : *it->second.AsList()) {
                const auto* s = v.AsBytes();
                if (s == nullptr)
                    continue;
                if (s->size() == 6U) {
                    IpAddress::V4Bytes ip{
                        static_cast<std::uint8_t>((*s)[0]), static_cast<std::uint8_t>((*s)[1]),
                        static_cast<std::uint8_t>((*s)[2]), static_cast<std::uint8_t>((*s)[3])};
                    const auto port = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(static_cast<std::uint8_t>((*s)[4])) << 8U) |
                        static_cast<std::uint16_t>(static_cast<std::uint8_t>((*s)[5])));
                    if (port != 0U) {
                        msg.peers.push_back(Endpoint{IpAddress(ip), port});
                    }
                } else if (s->size() == 18U) {
                    IpAddress::V6Bytes ip{};
                    std::memcpy(ip.data(), s->data(), 16U);
                    const auto port = static_cast<std::uint16_t>(
                        (static_cast<std::uint16_t>(static_cast<std::uint8_t>((*s)[16])) << 8U) |
                        static_cast<std::uint16_t>(static_cast<std::uint8_t>((*s)[17])));
                    if (port != 0U) {
                        msg.peers.push_back(Endpoint{IpAddress(ip), port});
                    }
                }
            }
        }
        return msg;
    }

    if (y == "e") {
        msg.type = KrpcType::Error;
        if (const auto e_it = root->find("e"); e_it != root->end() && e_it->second.IsList()) {
            const auto& list = *e_it->second.AsList();
            if (list.size() >= 2U && list[0].IsInt() && list[1].IsBytes()) {
                msg.error_code = *list[0].AsInt();
                msg.error_message = *list[1].AsBytes();
            }
        }
        return msg;
    }

    return MakeError(ErrorCode::ParseError, "Unknown KRPC message type");
}

} // namespace harbour
