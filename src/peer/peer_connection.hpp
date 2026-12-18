#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "peer/mse_handshake.hpp"
#include "peer/peer_codec.hpp"
#include "peer/peer_wire_transport.hpp"
#include "platform/poller.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

enum class PeerState { Connecting, MseHandshaking, Handshaking, Active, Closing };

struct BlockId {
    std::uint32_t piece{0};
    std::uint32_t offset{0};
    std::uint32_t length{0};

    [[nodiscard]] bool operator==(const BlockId&) const = default;
};

class PeerConnection {
public:
    PeerConnection(std::uint64_t id, std::unique_ptr<PeerWireTransport> transport, bool incoming);

    [[nodiscard]] std::uint64_t Id() const noexcept { return id_; }
    void SetId(std::uint64_t id) noexcept { id_ = id; }
    [[nodiscard]] PeerState State() const noexcept { return state_; }
    void SetState(PeerState st) noexcept { state_ = st; }

    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept {
        return transport_->NativeHandle();
    }
    [[nodiscard]] Endpoint RemoteEndpoint() const noexcept { return transport_->RemoteEndpoint(); }
    [[nodiscard]] bool IsEncrypted() const noexcept { return transport_->IsEncrypted(); }
    [[nodiscard]] TransportKind Transport() const noexcept { return transport_->Kind(); }
    [[nodiscard]] bool IsIncoming() const noexcept { return incoming_; }
    void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept {
        transport_->EnableEncryption(tx_cipher, rx_cipher);
    }
    void PrependRx(std::span<const std::byte> prefix) {
        rx_buf_.insert(rx_buf_.begin(), prefix.begin(), prefix.end());
    }

    [[nodiscard]] PollEvents DesiredPollEvents() const noexcept;

    void QueueRawSend(std::span<const std::byte> data);
    void QueueMessage(const WireMessage& msg);
    [[nodiscard]] bool HasPendingWrite() const noexcept { return !tx_buf_.empty(); }

    [[nodiscard]] Result<bool> FlushSend(std::size_t max_bytes = 262144U);
    [[nodiscard]] Result<std::size_t> PumpRecv(std::size_t max_bytes = 262144U);

    [[nodiscard]] std::span<const std::byte> RxBuffer() const noexcept { return rx_buf_; }
    void ConsumeRx(std::size_t count);

    void MarkHandshakeSent() noexcept { handshake_sent_ = true; }
    [[nodiscard]] bool HandshakeSent() const noexcept { return handshake_sent_; }

    void SetPeerHandshake(const PeerHandshake& hs);
    [[nodiscard]] const PeerHandshake& RemoteHandshake() const noexcept { return remote_hs_; }
    [[nodiscard]] std::string ClientName() const;

    void InitBitfield(std::uint32_t piece_count);
    void SetBitfield(std::span<const std::byte> bf);
    void SetPeerHasAll();
    void SetPeerHasNone();
    void SetPeerHasPiece(std::uint32_t piece_index);
    [[nodiscard]] bool PeerHasPiece(std::uint32_t piece_index) const noexcept;
    [[nodiscard]] const std::vector<bool>& PeerPieces() const noexcept { return peer_pieces_; }
    [[nodiscard]] std::size_t PeerHaveCount() const noexcept { return peer_have_count_; }

    bool peer_choking{true};
    bool peer_interested{false};
    bool am_choking{true};
    bool am_interested{false};
    bool snubbed{false};
    bool peer_supports_v2{false};
    bool peer_supports_fast{false};
    bool peer_upload_only{false};
    std::optional<std::chrono::steady_clock::time_point> seed_close_at;
    InfoHash negotiated_info_hash{};
    std::vector<std::uint32_t> peer_allowed_fast;
    std::vector<std::uint32_t> local_allowed_fast;
    std::vector<std::uint32_t> peer_suggested_pieces;

    struct OutboundRequest {
        BlockId block;
        std::chrono::steady_clock::time_point sent_at{};
    };

    std::vector<OutboundRequest> outbound_requests;
    std::deque<BlockId> incoming_requests;
    std::optional<std::uint8_t> peer_ut_metadata_id;
    std::optional<std::uint8_t> peer_ut_pex_id;
    std::optional<std::uint8_t> peer_ut_holepunch_id;
    std::uint16_t peer_listen_port{0};
    std::uint32_t peer_reqq{250U};
    std::optional<std::uint32_t> peer_metadata_size;
    std::string peer_client_version;
    std::optional<std::vector<std::byte>> deferred_bitfield;
    bool deferred_have_all{false};
    bool deferred_have_none{false};
    std::vector<std::uint32_t> deferred_haves;
    std::unique_ptr<MseInitiator> mse_initiator;
    std::unique_ptr<MseResponder> mse_responder;

    std::chrono::steady_clock::time_point last_rx_time{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point last_tx_time{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point last_piece_time{std::chrono::steady_clock::now()};

    void RecordDownloadBytes(std::size_t n) noexcept { bytes_down_window_ += n; }
    void RecordUploadBytes(std::size_t n) noexcept { bytes_up_window_ += n; }
    void TickRates(double elapsed_sec) noexcept;
    [[nodiscard]] double DownloadRateBps() const noexcept { return ema_down_bps_; }
    [[nodiscard]] double UploadRateBps() const noexcept { return ema_up_bps_; }
    [[nodiscard]] std::size_t DesiredPipelineDepth() const noexcept;

    void Close() noexcept;

private:
    std::uint64_t id_{0};
    std::unique_ptr<PeerWireTransport> transport_;
    bool incoming_{false};
    PeerState state_{PeerState::Connecting};
    bool handshake_sent_{false};
    PeerHandshake remote_hs_{};

    std::vector<std::byte> rx_buf_;
    std::vector<std::byte> tx_buf_;
    std::vector<bool> peer_pieces_;
    std::size_t peer_have_count_{0};

    std::size_t bytes_down_window_{0};
    std::size_t bytes_up_window_{0};
    double ema_down_bps_{0.0};
    double ema_up_bps_{0.0};
};

} // namespace harbour
