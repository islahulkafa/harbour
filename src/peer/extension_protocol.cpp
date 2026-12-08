#include "peer/extension_protocol.hpp"

#include <algorithm>
#include <cstring>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

constexpr std::uint32_t kMaxMetadataBytes = 16U * 1024U * 1024U;

void AppendCompactV4List(std::span<const Endpoint> eps, std::string& out) {
    for (const auto& ep : eps) {
        if (!ep.ip.IsV4()) continue;
        const auto& v4 = ep.ip.AsV4();
        out.push_back(static_cast<char>(v4[0]));
        out.push_back(static_cast<char>(v4[1]));
        out.push_back(static_cast<char>(v4[2]));
        out.push_back(static_cast<char>(v4[3]));
        out.push_back(static_cast<char>((ep.port >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(ep.port & 0xFFU));
    }
}

void ParseCompactV4List(std::string_view raw, std::vector<Endpoint>& out) {
    for (std::size_t i = 0; i + 6U <= raw.size(); i += 6U) {
        IpAddress::V4Bytes ip{
            static_cast<std::uint8_t>(raw[i]),
            static_cast<std::uint8_t>(raw[i + 1U]),
            static_cast<std::uint8_t>(raw[i + 2U]),
            static_cast<std::uint8_t>(raw[i + 3U])
        };
        const auto port = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 4U])) << 8U) |
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 5U]))
        );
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
            static_cast<std::uint16_t>(static_cast<std::uint8_t>(raw[i + 17U]))
        );
        if (port != 0U) {
            out.push_back(Endpoint{IpAddress(ip), port});
        }
    }
}

} // namespace

std::vector<std::byte> EncodeExtendedHandshake(
    std::uint16_t listen_port,
    std::uint32_t metadata_size,
    bool is_private,
    bool enable_pex
) {
    BencodeDict m;
    m.emplace("ut_metadata", BencodeValue{static_cast<std::int64_t>(kLocalUtMetadataId)});
    if (!is_private && enable_pex) {
        m.emplace("ut_pex", BencodeValue{static_cast<std::int64_t>(kLocalUtPexId)});
    }

    BencodeDict root;
    root.emplace("m", BencodeValue{std::move(m)});
    if (metadata_size > 0U) {
        root.emplace("metadata_size", BencodeValue{static_cast<std::int64_t>(metadata_size)});
    }
    if (listen_port > 0U) {
        root.emplace("p", BencodeValue{static_cast<std::int64_t>(listen_port)});
    }
    root.emplace("v", BencodeValue{std::string("Harbour 0.1")});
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
                if (v > 0 && v <= 255) hs.ut_metadata_id = static_cast<std::uint8_t>(v);
            }
            if (const auto it = m->find("ut_pex"); it != m->end() && it->second.IsInt()) {
                const auto v = *it->second.AsInt();
                if (v > 0 && v <= 255) hs.ut_pex_id = static_cast<std::uint8_t>(v);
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
        if (p > 0 && p <= 65535) hs.listen_port = static_cast<std::uint16_t>(p);
    }
    if (const auto it = dict->find("v"); it != dict->end() && it->second.IsBytes()) {
        hs.client_version = *it->second.AsBytes();
    }
    return hs;
}

std::vector<std::byte> EncodeMetadataRequest(std::uint32_t piece) {
    BencodeDict dict;
    dict.emplace("msg_type", BencodeValue{std::int64_t{0}});
    dict.emplace("piece", BencodeValue{static_cast<std::int64_t>(piece)});
    return EncodeBencode(BencodeValue{std::move(dict)});
}

std::vector<std::byte> EncodeMetadataData(
    std::uint32_t piece,
    std::uint32_t total_size,
    std::span<const std::byte> slice
) {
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
    if (mt_it == dict->end() || !mt_it->second.IsInt() ||
        pc_it == dict->end() || !pc_it->second.IsInt()) {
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
    if (const auto ts_it = dict->find("total_size"); ts_it != dict->end() && ts_it->second.IsInt()) {
        const auto ts = *ts_it->second.AsInt();
        if (ts >= 0 && ts <= static_cast<std::int64_t>(kMaxMetadataBytes)) {
            msg.total_size = static_cast<std::uint32_t>(ts);
        }
    }
    const auto trailing = payload.subspan(prefix->second);
    msg.data.assign(trailing.begin(), trailing.end());
    return msg;
}

MetadataFetcher::MetadataFetcher(
    std::optional<InfoHash> expected_v1,
    std::optional<Sha256Hash> expected_v2
)
    : expected_v1_(expected_v1),
      expected_v2_(expected_v2) {}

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

std::vector<std::uint32_t> MetadataFetcher::PickRequests(
    std::uint64_t peer_id,
    std::size_t max_requests
) {
    std::vector<std::uint32_t> reqs;
    for (std::uint32_t i = 0; i < pieces_.size() && reqs.size() < max_requests; ++i) {
        if (pieces_[i].state == SlotState::Free) {
            pieces_[i].state = SlotState::Requested;
            pieces_[i].peer_id = peer_id;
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
        }
    }
}

Result<std::optional<TorrentMeta>> MetadataFetcher::OnPieceData(
    std::uint32_t piece,
    std::span<const std::byte> slice
) {
    if (piece >= pieces_.size() || total_size_ == 0U) {
        return MakeError(ErrorCode::OutOfRange, "Metadata piece out of range");
    }
    const std::uint32_t expected_len =
        (piece + 1U == pieces_.size())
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

std::optional<std::vector<std::byte>> PexState::BuildDeltaMessage(
    std::span<const Endpoint> current_peers
) {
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
    std::string added_flags(added.size(), '\0');
    AppendCompactV4List(added, added_raw);
    std::string dropped_raw;
    AppendCompactV4List(dropped, dropped_raw);

    BencodeDict dict;
    dict.emplace("added", BencodeValue{std::move(added_raw)});
    dict.emplace("added.f", BencodeValue{std::move(added_flags)});
    dict.emplace("dropped", BencodeValue{std::move(dropped_raw)});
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

} // namespace harbour
