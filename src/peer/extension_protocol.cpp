#include "peer/extension_protocol.hpp"

#include <algorithm>

#include "core/rust_ffi.hpp"
#include "core/version.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

constexpr std::uint32_t kMaxMetadataBytes = 16U * 1024U * 1024U;

HarbourFfiByteView ByteView(std::span<const std::byte> data) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()};
}

HarbourIpAddr ToFfiIp(const IpAddress& ip) {
    HarbourIpAddr result{};
    result.is_v6 = ip.IsV6();
    if (ip.IsV6()) {
        std::ranges::copy(ip.AsV6(), result.bytes);
    } else {
        std::ranges::copy(ip.AsV4(), result.bytes);
    }
    return result;
}

IpAddress FromFfiIp(const HarbourIpAddr& ip) {
    if (ip.is_v6) {
        IpAddress::V6Bytes bytes{};
        std::copy_n(ip.bytes, bytes.size(), bytes.begin());
        return IpAddress(bytes);
    }
    IpAddress::V4Bytes bytes{};
    std::copy_n(ip.bytes, bytes.size(), bytes.begin());
    return IpAddress(bytes);
}

std::vector<HarbourEndpoint> ToFfiEndpoints(std::span<const Endpoint> endpoints) {
    std::vector<HarbourEndpoint> result;
    result.reserve(endpoints.size());
    for (const auto& ep : endpoints) {
        result.push_back({ToFfiIp(ep.ip), ep.port});
    }
    return result;
}

std::vector<Endpoint> FromFfiEndpoints(const HarbourEndpointList& endpoints) {
    std::vector<Endpoint> result;
    result.reserve(endpoints.len);
    for (std::size_t i = 0; i < endpoints.len; ++i) {
        const auto& ep = endpoints.items[i];
        result.push_back({FromFfiIp(ep.ip), ep.port});
    }
    return result;
}

std::vector<std::byte> EncodeMetadata(MetadataMsgType type, std::uint32_t piece,
                                      std::uint32_t total_size, std::span<const std::byte> data) {
    ffi::ScopedFfiBytes out;
    if (harbour_rs_ext_metadata_encode(static_cast<std::uint8_t>(type), piece, total_size,
                                       ByteView(data), &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

} // namespace

std::vector<std::byte> EncodeExtendedHandshake(std::uint16_t listen_port,
                                               std::uint32_t metadata_size, bool is_private,
                                               bool enable_pex, bool enable_holepunch,
                                               std::optional<IpAddress> your_ip, std::uint32_t reqq,
                                               bool upload_only, bool anonymous_mode) {
    HarbourExtendedHandshake input{};
    input.ut_metadata_id = kLocalUtMetadataId;
    input.ut_pex_id = !is_private && enable_pex ? kLocalUtPexId : 0U;
    input.ut_holepunch_id = !is_private && enable_holepunch ? kLocalUtHolepunchId : 0U;
    input.metadata_size = metadata_size;
    input.listen_port = anonymous_mode ? 0U : listen_port;
    if (your_ip) {
        input.your_ip = ToFfiIp(*your_ip);
        input.has_your_ip = true;
    }
    input.reqq = reqq;
    input.upload_only = upload_only;
    const auto client = anonymous_mode ? std::string{} : "Harbour " + std::string(CoreVersion());
    ffi::ScopedFfiBytes out;
    if (harbour_rs_ext_handshake_encode(&input, ByteView(std::as_bytes(std::span(client))),
                                        &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<ExtendedHandshake> ParseExtendedHandshake(std::span<const std::byte> payload) {
    ffi::ScopedFfiHandle<HarbourExtendedHandshake, harbour_rs_free_extended_handshake> out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_ext_handshake_parse(ByteView(payload), &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    const auto optional_id = [](std::uint8_t id) -> std::optional<std::uint8_t> {
        return id == 0U ? std::nullopt : std::optional{id};
    };
    ExtendedHandshake result;
    result.ut_metadata_id = optional_id(out.raw.ut_metadata_id);
    result.ut_pex_id = optional_id(out.raw.ut_pex_id);
    result.ut_holepunch_id = optional_id(out.raw.ut_holepunch_id);
    result.metadata_size = out.raw.metadata_size;
    result.listen_port = out.raw.listen_port;
    result.client_version = ffi::FfiBytesToString(out.raw.client_version);
    if (out.raw.has_your_ip) {
        result.your_ip = FromFfiIp(out.raw.your_ip);
    }
    if (out.raw.reqq != 0U) {
        result.reqq = out.raw.reqq;
    }
    result.upload_only = out.raw.upload_only;
    return result;
}

std::vector<std::byte> EncodeMetadataRequest(std::uint32_t piece) {
    return EncodeMetadata(MetadataMsgType::Request, piece, 0, {});
}

std::vector<std::byte> EncodeMetadataData(std::uint32_t piece, std::uint32_t total_size,
                                          std::span<const std::byte> slice) {
    return EncodeMetadata(MetadataMsgType::Data, piece, total_size, slice);
}

std::vector<std::byte> EncodeMetadataReject(std::uint32_t piece) {
    return EncodeMetadata(MetadataMsgType::Reject, piece, 0, {});
}

Result<MetadataMessage> ParseMetadataMessage(std::span<const std::byte> payload) {
    HarbourMetadataMessage out{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_ext_metadata_parse(ByteView(payload), &out, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    if (out.payload_offset > payload.size()) {
        return MakeError(ErrorCode::InternalFault, "Invalid metadata offset from Rust");
    }
    const auto trailing = payload.subspan(out.payload_offset);
    return MetadataMessage{static_cast<MetadataMsgType>(out.kind),
                           out.piece,
                           out.total_size,
                           {trailing.begin(), trailing.end()}};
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

    const auto added_wire = ToFfiEndpoints(added);
    const auto dropped_wire = ToFfiEndpoints(dropped);
    ffi::ScopedFfiBytes out;
    if (harbour_rs_ext_pex_encode(added_wire.data(), added_wire.size(), dropped_wire.data(),
                                  dropped_wire.size(), &out.raw) != HARBOUR_FFI_OK) {
        return std::nullopt;
    }
    for (const auto& ep : added) {
        last_sent_peers_.insert(ep);
    }
    for (const auto& ep : dropped) {
        last_sent_peers_.erase(ep);
    }
    return out.ToVector();
}

Result<PexMessage> ParsePexMessage(std::span<const std::byte> payload) {
    ffi::ScopedFfiHandle<HarbourPexMessage, harbour_rs_free_pex_message> out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_ext_pex_parse(ByteView(payload), &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return PexMessage{FromFfiEndpoints(out.raw.added), FromFfiEndpoints(out.raw.dropped)};
}

std::vector<std::byte> EncodeHolepunchMessage(const HolepunchMessage& msg) {
    const HarbourHolepunchMessage input{static_cast<std::uint8_t>(msg.type),
                                        {ToFfiIp(msg.endpoint.ip), msg.endpoint.port},
                                        static_cast<std::uint32_t>(msg.error)};
    ffi::ScopedFfiBytes out;
    if (harbour_rs_ext_holepunch_encode(&input, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<HolepunchMessage> ParseHolepunchMessage(std::span<const std::byte> payload) {
    HarbourHolepunchMessage out{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_ext_holepunch_parse(ByteView(payload), &out, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return HolepunchMessage{static_cast<HolepunchMsgType>(out.kind),
                            {FromFfiIp(out.endpoint.ip), out.endpoint.port},
                            static_cast<HolepunchError>(out.error)};
}

} // namespace harbour
