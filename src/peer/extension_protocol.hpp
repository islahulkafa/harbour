#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "platform/endpoint.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

inline constexpr std::uint8_t kLocalUtMetadataId = 1U;
inline constexpr std::uint8_t kLocalUtPexId = 2U;
inline constexpr std::uint8_t kLocalUtHolepunchId = 3U;
inline constexpr std::uint32_t kMetadataPieceSize = 16384U;

struct ExtendedHandshake {
    std::optional<std::uint8_t> ut_metadata_id;
    std::optional<std::uint8_t> ut_pex_id;
    std::optional<std::uint8_t> ut_holepunch_id;
    std::uint32_t metadata_size{0};
    std::uint16_t listen_port{0};
    std::string client_version;
    std::optional<IpAddress> your_ip;
    std::optional<std::uint32_t> reqq;
    bool upload_only{false};
};

enum class HolepunchMsgType : std::uint8_t { Rendezvous = 0, Connect = 1, Error = 2 };

enum class HolepunchError : std::uint32_t {
    None = 0,
    NoSuchPeer = 1,
    NotConnected = 2,
    NoSupport = 3,
    NoSelf = 4
};

struct HolepunchMessage {
    HolepunchMsgType type{HolepunchMsgType::Rendezvous};
    Endpoint endpoint{};
    HolepunchError error{HolepunchError::None};
};

enum class MetadataMsgType : std::int64_t { Request = 0, Data = 1, Reject = 2 };

struct MetadataMessage {
    MetadataMsgType type{MetadataMsgType::Request};
    std::uint32_t piece{0};
    std::uint32_t total_size{0};
    std::vector<std::byte> data;
};

struct PexMessage {
    std::vector<Endpoint> added;
    std::vector<Endpoint> dropped;
};

[[nodiscard]] std::vector<std::byte>
EncodeExtendedHandshake(std::uint16_t listen_port, std::uint32_t metadata_size, bool is_private,
                        bool enable_pex, bool enable_holepunch = false,
                        std::optional<IpAddress> your_ip = std::nullopt, std::uint32_t reqq = 250U,
                        bool upload_only = false, bool anonymous_mode = false);

[[nodiscard]] Result<ExtendedHandshake> ParseExtendedHandshake(std::span<const std::byte> payload);

[[nodiscard]] std::vector<std::byte> EncodeMetadataRequest(std::uint32_t piece);
[[nodiscard]] std::vector<std::byte>
EncodeMetadataData(std::uint32_t piece, std::uint32_t total_size, std::span<const std::byte> slice);
[[nodiscard]] std::vector<std::byte> EncodeMetadataReject(std::uint32_t piece);
[[nodiscard]] Result<MetadataMessage> ParseMetadataMessage(std::span<const std::byte> payload);

class MetadataFetcher {
public:
    explicit MetadataFetcher(std::optional<InfoHash> expected_v1,
                             std::optional<Sha256Hash> expected_v2 = std::nullopt);

    void SetTotalSize(std::uint32_t total_size);
    [[nodiscard]] bool HasSize() const noexcept { return total_size_ > 0U; }
    [[nodiscard]] std::uint32_t PieceCount() const noexcept {
        return static_cast<std::uint32_t>(pieces_.size());
    }

    [[nodiscard]] std::vector<std::uint32_t>
    PickRequests(std::uint64_t peer_id, std::size_t max_requests,
                 std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    void CancelPeer(std::uint64_t peer_id);
    void OnPieceReject(std::uint32_t piece, std::uint64_t peer_id);
    void ExpireStaleRequests(std::chrono::steady_clock::time_point now,
                             std::chrono::seconds timeout = std::chrono::seconds(10));

    [[nodiscard]] Result<std::optional<TorrentMeta>> OnPieceData(std::uint32_t piece,
                                                                 std::span<const std::byte> slice);

private:
    enum class SlotState { Free, Requested, Received };
    struct PieceSlot {
        SlotState state{SlotState::Free};
        std::uint64_t peer_id{0};
        std::chrono::steady_clock::time_point requested_at{};
        std::vector<std::byte> data;
    };

    void ResetPieces();

    std::optional<InfoHash> expected_v1_;
    std::optional<Sha256Hash> expected_v2_;
    std::uint32_t total_size_{0};
    std::vector<PieceSlot> pieces_;
    std::size_t received_count_{0};
};

class PexState {
public:
    [[nodiscard]] std::optional<std::vector<std::byte>>
    BuildDeltaMessage(std::span<const Endpoint> current_peers);

private:
    std::set<Endpoint> last_sent_peers_;
};

[[nodiscard]] Result<PexMessage> ParsePexMessage(std::span<const std::byte> payload);

[[nodiscard]] std::vector<std::byte> EncodeHolepunchMessage(const HolepunchMessage& msg);
[[nodiscard]] Result<HolepunchMessage> ParseHolepunchMessage(std::span<const std::byte> payload);

} // namespace harbour
