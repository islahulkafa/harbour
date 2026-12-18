#include "peer/extension_protocol.hpp"

#include <algorithm>
#include <cstring>

#include "bencode/bencode.hpp"
#include "core/version.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

constexpr std::uint32_t kMaxMetadataBytes = 16U * 1024U * 1024U;

void ParseCompactV4List(std::string_view raw, std::vector<Endpoint>& out) {
    for (std::size_t i = 0; i + 6U <= raw.size(); i += 6U) {
        IpAddress::V4Bytes ip{
            static_cast<std::uint8_t>(raw[i]), static_cast<std::uint8_t>(raw[i + 1U]),
            static_cast<std::uint8_t>(raw[i + 2U]), static_cast<std::uint8_t>(raw[i + 3U])};
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 4U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 5U])));
        if (port != 0U) {
            out.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

void ParseCompactV6List(std::string_view raw, std::vector<Endpoint>& out) {
    for (std::size_t i = 0; i + 18U <= raw.size(); i += 18U) {
        IpAddress::V6Bytes ip{};
        std::memcpy(ip.data(), raw.data() + i, 16U);
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 16U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 17U])));
        if (port != 0U) {
            out.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

} // namespace

std::vector<std::byte> EncodeExtendedHandshake(std::uint16_t listen_port,
                                               std::uint32_t metadata_size, bool is_private,
                                               bool enable_pex, bool enable_holepunch,
                                               std::optional<IpAddress> your_ip, std::uint32_t reqq,
                                               bool upload_only, bool anonymous_mode) {
    BencodeDict m;
    m.emplace("ut_metadata", BencodeValue{static_cast<std::int64_t>(kLocalUtMetadataId)});
    if (!is_private && enable_pex) {
        m.emplace("ut_pex", BencodeValue{static_cast<std::int64_t>(kLocalUtPexId)});
    }
    if (!is_private && enable_holepunch) {
        m.emplace("ut_holepunch", BencodeValue{static_cast<std::int64_t>(kLocalUtHolepunchId)});
    }

    BencodeDict root;
    root.emplace("m", BencodeValue{std::move(m)});
    if (metadata_size > 0U) {
        root.emplace("metadata_size", BencodeValue{static_cast<std::int64_t>(metadata_size)});
    }
    if (!anonymous_mode && listen_port > 0U) {
        root.emplace("p", BencodeValue{static_cast<std::int64_t>(listen_port)});
    }
    if (reqq > 0U) {
        root.emplace("reqq", BencodeValue{static_cast<std::int64_t>(reqq)});
    }
    if (upload_only) {
        root.emplace("upload_only", BencodeValue{std::int64_t{1}});
    }
    if (your_ip.has_value()) {
        if (your_ip->IsV4()) {
            const auto& v4 = your_ip->AsV4();
            root.emplace("yourip",
                         BencodeValue{std::string(reinterpret_cast<const char*>(v4.data()), 4U)});
        } else {
            const auto& v6 = your_ip->AsV6();
            root.emplace("yourip",
                         BencodeValue{std::string(reinterpret_cast<const char*>(v6.data()), 16U)});
        }
    }
    if (!anonymous_mode) {
        root.emplace("v", BencodeValue{std::string("Harbour ") + std::string(CoreVersion())});
    }
    return EncodeBencode(BencodeValue{std::move(root)});
}

Result<ExtendedHandshake> ParseExtendedHandshake(std::span<const std::byte> payload) {
    auto decoded = DecodeBencode(payload);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Extended handshake is not a dictionary");
    }

    ExtendedHandshake hs;
    if (const auto mit = dict->find("m"); mit != dict->end()) {
        if (const auto* m = mit->second.AsDict()) {
            if (const auto it = m->find("ut_metadata"); it != m->end() && it->second.IsInt()) {
                const auto v = *it->second.AsInt();
                if (v > 0 && v <= 255)
                    hs.ut_metadata_id = static_cast<std::uint8_t>(v);
            }
            if (const auto it = m->find("ut_pex"); it != m->end() && it->second.IsInt()) {
                const auto v = *it->second.AsInt();
                if (v > 0 && v <= 255)
                    hs.ut_pex_id = static_cast<std::uint8_t>(v);
            }
            if (const auto it = m->find("ut_holepunch"); it != m->end() && it->second.IsInt()) {
                const auto v = *it->second.AsInt();
                if (v > 0 && v <= 255)
                    hs.ut_holepunch_id = static_cast<std::uint8_t>(v);
            }
        }
    }
    if (const auto it = dict->find("metadata_size"); it != dict->end() && it->second.IsInt()) {
        const auto sz = *it->second.AsInt();
        if (sz > 0 && sz <= static_cast<std::int64_t>(kMaxMetadataBytes)) {
            hs.metadata_size = static_cast<std::uint32_t>(sz);
        }
    }
    if (const auto it = dict->find("p"); it != dict->end() && it->second.IsInt()) {
        const auto p = *it->second.AsInt();
        if (p > 0 && p <= 65535)
            hs.listen_port = static_cast<std::uint16_t>(p);
    }
    if (const auto it = dict->find("v"); it != dict->end() && it->second.IsBytes()) {
        hs.client_version = *it->second.AsBytes();
    }
    if (const auto it = dict->find("reqq"); it != dict->end() && it->second.IsInt()) {
        const auto rq = *it->second.AsInt();
        if (rq > 0) {
            hs.reqq = static_cast<std::uint32_t>(std::clamp<std::int64_t>(rq, 1, 2000));
        }
    }
    if (const auto it = dict->find("upload_only"); it != dict->end() && it->second.IsInt()) {
        hs.upload_only = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("yourip"); it != dict->end() && it->second.IsBytes()) {
        const auto& raw = *it->second.AsBytes();
        if (raw.size() == 4U) {
            IpAddress::V4Bytes ip{
                static_cast<std::uint8_t>(raw[0]), static_cast<std::uint8_t>(raw[1]),
                static_cast<std::uint8_t>(raw[2]), static_cast<std::uint8_t>(raw[3])};
            hs.your_ip = IpAddress(ip);
        } else if (raw.size() == 16U) {
            IpAddress::V6Bytes ip{};
            std::memcpy(ip.data(), raw.data(), 16U);
            hs.your_ip = IpAddress(ip);
        }
    }
    return hs;
}

std::vector<std::byte> EncodeMetadataRequest(std::uint32_t piece) {
    BencodeDict dict;
    dict.emplace("msg_type", BencodeValue{std::int64_t{0}});
    dict.emplace("piece", BencodeValue{static_cast<std::int64_t>(piece)});
    return EncodeBencode(BencodeValue{std::move(dict)});
}

std::vector<std::byte> EncodeMetadataData(std::uint32_t piece, std::uint32_t total_size,
                                          std::span<const std::byte> slice) {
    BencodeDict dict;
    dict.emplace("msg_type", BencodeValue{std::int64_t{1}});
    dict.emplace("piece", BencodeValue{static_cast<std::int64_t>(piece)});
    dict.emplace("total_size", BencodeValue{static_cast<std::int64_t>(total_size)});
    auto out = EncodeBencode(BencodeValue{std::move(dict)});
    out.insert(out.end(), slice.begin(), slice.end());
    return out;
}

std::vector<std::byte> EncodeMetadataReject(std::uint32_t piece) {
    BencodeDict dict;
    dict.emplace("msg_type", BencodeValue{std::int64_t{2}});
    dict.emplace("piece", BencodeValue{static_cast<std::int64_t>(piece)});
    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<MetadataMessage> ParseMetadataMessage(std::span<const std::byte> payload) {
    auto prefix = DecodeBencodePrefix(payload);
    if (!prefix) {
        return std::unexpected(prefix.error());
    }
    const auto* dict = prefix->first.AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Metadata message is not a dictionary");
    }

    const auto mt_it = dict->find("msg_type");
    const auto pc_it = dict->find("piece");
    if (mt_it == dict->end() || !mt_it->second.IsInt() || pc_it == dict->end() ||
        !pc_it->second.IsInt()) {
        return MakeError(ErrorCode::ParseError, "Metadata message missing msg_type or piece");
    }
    const std::int64_t mt = *mt_it->second.AsInt();
    const std::int64_t pc = *pc_it->second.AsInt();
    if (mt < 0 || mt > 2 || pc < 0) {
        return MakeError(ErrorCode::OutOfRange, "Invalid metadata msg_type or piece");
    }

    MetadataMessage msg;
    msg.type = static_cast<MetadataMsgType>(mt);
    msg.piece = static_cast<std::uint32_t>(pc);
    if (const auto ts_it = dict->find("total_size");
        ts_it != dict->end() && ts_it->second.IsInt()) {
        const auto ts = *ts_it->second.AsInt();
        if (ts >= 0 && ts <= static_cast<std::int64_t>(kMaxMetadataBytes)) {
            msg.total_size = static_cast<std::uint32_t>(ts);
        }
    }
    const auto trailing = payload.subspan(prefix->second);
    msg.data.assign(trailing.begin(), trailing.end());
    return msg;
}

MetadataFetcher::MetadataFetcher(std::optional<InfoHash> expected_v1,
                                 std::optional<Sha256Hash> expected_v2)
    : expected_v1_(expected_v1), expected_v2_(expected_v2) {}

void MetadataFetcher::SetTotalSize(std::uint32_t total_size) {
    if (total_size == 0U || total_size > kMaxMetadataBytes || total_size_ == total_size) {
        return;
    }
    total_size_ = total_size;
    ResetPieces();
}

void MetadataFetcher::ResetPieces() {
    const std::uint32_t count = (total_size_ + kMetadataPieceSize - 1U) / kMetadataPieceSize;
    pieces_.assign(count, PieceSlot{});
    received_count_ = 0U;
}

std::vector<std::uint32_t>
MetadataFetcher::PickRequests(std::uint64_t peer_id, std::size_t max_requests,
                              std::chrono::steady_clock::time_point now) {
    std::vector<std::uint32_t> reqs;
    for (std::uint32_t i = 0; i < pieces_.size() && reqs.size() < max_requests; ++i) {
        if (pieces_[i].state == SlotState::Free) {
            pieces_[i].state = SlotState::Requested;
            pieces_[i].peer_id = peer_id;
            pieces_[i].requested_at = now;
            reqs.push_back(i);
        }
    }
    return reqs;
}

void MetadataFetcher::CancelPeer(std::uint64_t peer_id) {
    for (auto& slot : pieces_) {
        if (slot.state == SlotState::Requested && slot.peer_id == peer_id) {
            slot.state = SlotState::Free;
            slot.peer_id = 0;
            slot.requested_at = {};
        }
    }
}

void MetadataFetcher::OnPieceReject(std::uint32_t piece, std::uint64_t peer_id) {
    if (piece >= pieces_.size()) {
        return;
    }
    auto& slot = pieces_[piece];
    if (slot.state == SlotState::Requested && slot.peer_id == peer_id) {
        slot.state = SlotState::Free;
        slot.peer_id = 0;
        slot.requested_at = {};
    }
}

void MetadataFetcher::ExpireStaleRequests(std::chrono::steady_clock::time_point now,
                                          std::chrono::seconds timeout) {
    for (auto& slot : pieces_) {
        if (slot.state == SlotState::Requested && now - slot.requested_at >= timeout) {
            slot.state = SlotState::Free;
            slot.peer_id = 0;
            slot.requested_at = {};
        }
    }
}

Result<std::optional<TorrentMeta>> MetadataFetcher::OnPieceData(std::uint32_t piece,
                                                                std::span<const std::byte> slice) {
    if (piece >= pieces_.size() || total_size_ == 0U) {
        return MakeError(ErrorCode::OutOfRange, "Metadata piece out of range");
    }
    const std::uint32_t expected_len = (piece + 1U == pieces_.size())
                                           ? (total_size_ - piece * kMetadataPieceSize)
                                           : kMetadataPieceSize;
    if (slice.size() != expected_len) {
        return MakeError(ErrorCode::ProtocolError, "Metadata piece size mismatch");
    }

    auto& slot = pieces_[piece];
    if (slot.state != SlotState::Received) {
        slot.state = SlotState::Received;
        slot.data.assign(slice.begin(), slice.end());
        ++received_count_;
    }

    if (received_count_ < pieces_.size()) {
        return std::optional<TorrentMeta>{std::nullopt};
    }

    std::vector<std::byte> assembled;
    assembled.reserve(total_size_);
    for (const auto& s : pieces_) {
        assembled.insert(assembled.end(), s.data.begin(), s.data.end());
    }

    if (expected_v1_.has_value() && Sha1Digest(assembled) != *expected_v1_) {
        ResetPieces();
        return MakeError(ErrorCode::HashMismatch, "Fetched metadata v1 info_hash mismatch");
    }
    if (expected_v2_.has_value() && Sha256Digest(assembled) != *expected_v2_) {
        ResetPieces();
        return MakeError(ErrorCode::HashMismatch, "Fetched metadata v2 info_hash mismatch");
    }

    auto parsed = ParseInfoDictionary(assembled);
    if (!parsed) {
        ResetPieces();
        return std::unexpected(parsed.error());
    }
    return std::optional<TorrentMeta>{std::move(*parsed)};
}

std::optional<std::vector<std::byte>>
PexState::BuildDeltaMessage(std::span<const Endpoint> current_peers) {
    std::set<Endpoint> current(current_peers.begin(), current_peers.end());
    std::vector<Endpoint> added;
    std::vector<Endpoint> dropped;

    for (const auto& ep : current) {
        if (!last_sent_peers_.contains(ep) && added.size() < 50U) {
            added.push_back(ep);
        }
    }
    for (const auto& ep : last_sent_peers_) {
        if (!current.contains(ep) && dropped.size() < 50U) {
            dropped.push_back(ep);
        }
    }

    if (added.empty() && dropped.empty()) {
        return std::nullopt;
    }

    for (const auto& ep : added) {
        last_sent_peers_.insert(ep);
    }
    for (const auto& ep : dropped) {
        last_sent_peers_.erase(ep);
    }

    std::string added_raw;
    std::string added6_raw;
    std::size_t v4_count = 0U;
    std::size_t v6_count = 0U;
    for (const auto& ep : added) {
        if (ep.ip.IsV4()) {
            ++v4_count;
            const auto& v4 = ep.ip.AsV4();
            added_raw.append(reinterpret_cast<const char*>(v4.data()), 4U);
            added_raw.push_back(static_cast<char>((ep.port >> 8U) & 0xFFU));
            added_raw.push_back(static_cast<char>(ep.port & 0xFFU));
        } else {
            ++v6_count;
            const auto& v6 = ep.ip.AsV6();
            added6_raw.append(reinterpret_cast<const char*>(v6.data()), 16U);
            added6_raw.push_back(static_cast<char>((ep.port >> 8U) & 0xFFU));
            added6_raw.push_back(static_cast<char>(ep.port & 0xFFU));
        }
    }
    std::string dropped_raw;
    std::string dropped6_raw;
    for (const auto& ep : dropped) {
        if (ep.ip.IsV4()) {
            const auto& v4 = ep.ip.AsV4();
            dropped_raw.append(reinterpret_cast<const char*>(v4.data()), 4U);
            dropped_raw.push_back(static_cast<char>((ep.port >> 8U) & 0xFFU));
            dropped_raw.push_back(static_cast<char>(ep.port & 0xFFU));
        } else {
            const auto& v6 = ep.ip.AsV6();
            dropped6_raw.append(reinterpret_cast<const char*>(v6.data()), 16U);
            dropped6_raw.push_back(static_cast<char>((ep.port >> 8U) & 0xFFU));
            dropped6_raw.push_back(static_cast<char>(ep.port & 0xFFU));
        }
    }

    BencodeDict dict;
    dict.emplace("added", BencodeValue{std::move(added_raw)});
    dict.emplace("added.f", BencodeValue{std::string(v4_count, '\0')});
    dict.emplace("dropped", BencodeValue{std::move(dropped_raw)});
    if (!added6_raw.empty()) {
        dict.emplace("added6", BencodeValue{std::move(added6_raw)});
        dict.emplace("added6.f", BencodeValue{std::string(v6_count, '\0')});
    }
    if (!dropped6_raw.empty()) {
        dict.emplace("dropped6", BencodeValue{std::move(dropped6_raw)});
    }
    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<PexMessage> ParsePexMessage(std::span<const std::byte> payload) {
    auto decoded = DecodeBencode(payload);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "PEX message is not a dictionary");
    }

    PexMessage msg;
    if (const auto it = dict->find("added"); it != dict->end() && it->second.IsBytes()) {
        ParseCompactV4List(*it->second.AsBytes(), msg.added);
    }
    if (const auto it = dict->find("added6"); it != dict->end() && it->second.IsBytes()) {
        ParseCompactV6List(*it->second.AsBytes(), msg.added);
    }
    if (const auto it = dict->find("dropped"); it != dict->end() && it->second.IsBytes()) {
        ParseCompactV4List(*it->second.AsBytes(), msg.dropped);
    }
    if (const auto it = dict->find("dropped6"); it != dict->end() && it->second.IsBytes()) {
        ParseCompactV6List(*it->second.AsBytes(), msg.dropped);
    }
    return msg;
}

std::vector<std::byte> EncodeHolepunchMessage(const HolepunchMessage& msg) {
    const bool is_v4 = msg.endpoint.ip.IsV4();
    const std::size_t addr_len = is_v4 ? 4U : 16U;
    std::vector<std::byte> out;
    out.reserve(2U + addr_len + 2U + 4U);
    out.push_back(static_cast<std::byte>(msg.type));
    out.push_back(static_cast<std::byte>(is_v4 ? 0U : 1U));
    if (is_v4) {
        const auto& v4 = msg.endpoint.ip.AsV4();
        for (std::uint8_t b : v4) {
            out.push_back(static_cast<std::byte>(b));
        }
    } else {
        const auto& v6 = msg.endpoint.ip.AsV6();
        for (std::uint8_t b : v6) {
            out.push_back(static_cast<std::byte>(b));
        }
    }
    out.push_back(static_cast<std::byte>((msg.endpoint.port >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(msg.endpoint.port & 0xFFU));
    const auto err = static_cast<std::uint32_t>(msg.error);
    out.push_back(static_cast<std::byte>((err >> 24U) & 0xFFU));
    out.push_back(static_cast<std::byte>((err >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((err >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(err & 0xFFU));
    return out;
}

Result<HolepunchMessage> ParseHolepunchMessage(std::span<const std::byte> payload) {
    if (payload.size() < 2U) {
        return MakeError(ErrorCode::ParseError, "Holepunch message too short");
    }
    const auto raw_type = std::to_integer<std::uint8_t>(payload[0]);
    if (raw_type > 2U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid holepunch message type");
    }
    const auto addr_type = std::to_integer<std::uint8_t>(payload[1]);
    if (addr_type > 1U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid holepunch address type");
    }
    const std::size_t addr_len = (addr_type == 0U) ? 4U : 16U;
    const std::size_t expected_len = 2U + addr_len + 2U + 4U;
    if (payload.size() != expected_len) {
        return MakeError(ErrorCode::ParseError, "Holepunch message length mismatch");
    }

    IpAddress ip;
    if (addr_type == 0U) {
        IpAddress::V4Bytes v4{};
        for (std::size_t i = 0; i < 4U; ++i) {
            v4[i] = std::to_integer<std::uint8_t>(payload[2U + i]);
        }
        ip = IpAddress(v4);
    } else {
        IpAddress::V6Bytes v6{};
        for (std::size_t i = 0; i < 16U; ++i) {
            v6[i] = std::to_integer<std::uint8_t>(payload[2U + i]);
        }
        ip = IpAddress(v6);
    }

    const std::size_t port_off = 2U + addr_len;
    const auto port = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(payload[port_off])) << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(payload[port_off + 1U])));

    const std::size_t err_off = port_off + 2U;
    const auto err_raw =
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[err_off])) << 24U) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[err_off + 1U])) << 16U) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[err_off + 2U])) << 8U) |
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[err_off + 3U]));

    HolepunchMessage msg;
    msg.type = static_cast<HolepunchMsgType>(raw_type);
    msg.endpoint = Endpoint{ip, port};
    msg.error = static_cast<HolepunchError>(err_raw);
    return msg;
}

} // namespace harbour
