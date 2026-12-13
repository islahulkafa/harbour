#include "peer/peer_connection.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace harbour {

PeerConnection::PeerConnection(std::uint64_t id, std::unique_ptr<PeerWireTransport> transport,
                               bool incoming)
    : id_(id), transport_(std::move(transport)), incoming_(incoming),
      state_(transport_->IsConnected() ? PeerState::Handshaking : PeerState::Connecting) {}

PollEvents PeerConnection::DesiredPollEvents() const noexcept {
    if (state_ == PeerState::Closing) {
        return PollEvents::None;
    }
    if (state_ == PeerState::Connecting) {
        return transport_->ConnectingPollEvents();
    }
    PollEvents ev = PollEvents::Read;
    if (!tx_buf_.empty() || transport_->HasPendingWrite()) {
        ev = ev | PollEvents::Write;
    }
    return ev;
}

void PeerConnection::QueueRawSend(std::span<const std::byte> data) {
    tx_buf_.insert(tx_buf_.end(), data.begin(), data.end());
}

void PeerConnection::QueueMessage(const WireMessage& msg) {
    const auto bytes = EncodeWireMessage(msg);
    QueueRawSend(bytes);
}

Result<bool> PeerConnection::FlushSend(std::size_t max_bytes) {
    if (state_ == PeerState::Connecting) {
        auto step = transport_->StepConnect();
        if (!step) {
            return std::unexpected(step.error());
        }
        if (*step) {
            state_ = PeerState::Handshaking;
        }
        return *step;
    }
    while ((!tx_buf_.empty() || transport_->HasPendingWrite()) && max_bytes > 0U) {
        const std::size_t chunk_len = std::min(tx_buf_.size(), max_bytes);
        auto sent = transport_->Send(std::span<const std::byte>(tx_buf_.data(), chunk_len));
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->bytes > 0) {
            tx_buf_.erase(tx_buf_.begin(),
                          tx_buf_.begin() + static_cast<std::ptrdiff_t>(sent->bytes));
            max_bytes -= sent->bytes;
            last_tx_time = std::chrono::steady_clock::now();
        }
        if (sent->would_block || sent->bytes == 0U) {
            break;
        }
    }
    return true;
}

Result<std::size_t> PeerConnection::PumpRecv(std::size_t max_bytes) {
    std::size_t total = 0;
    std::array<std::byte, 32768> scratch{};
    while (total < max_bytes) {
        const std::size_t to_read = std::min(scratch.size(), max_bytes - total);
        auto rec = transport_->Recv(std::span<std::byte>(scratch.data(), to_read));
        if (!rec) {
            return std::unexpected(rec.error());
        }
        if (rec->bytes > 0) {
            rx_buf_.insert(rx_buf_.end(), scratch.begin(),
                           scratch.begin() + static_cast<std::ptrdiff_t>(rec->bytes));
            total += rec->bytes;
            last_rx_time = std::chrono::steady_clock::now();
        }
        if (rec->closed) {
            return MakeError(ErrorCode::NetworkError, "Peer closed connection");
        }
        if (rec->would_block || rec->bytes == 0U) {
            break;
        }
    }
    return total;
}

void PeerConnection::ConsumeRx(std::size_t count) {
    const std::size_t n = std::min(count, rx_buf_.size());
    rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<std::ptrdiff_t>(n));
}

void PeerConnection::SetPeerHandshake(const PeerHandshake& hs) {
    remote_hs_ = hs;
    peer_supports_fast = hs.SupportsFast();
}

std::string PeerConnection::ClientName() const {
    const auto& pid = remote_hs_.peer_id;
    if (pid[0] == std::byte{'-'} && pid[7] == std::byte{'-'}) {
        return std::string(reinterpret_cast<const char*>(pid.data() + 1), 6U);
    }
    return "Unknown";
}

void PeerConnection::InitBitfield(std::uint32_t piece_count) {
    peer_pieces_.assign(piece_count, false);
    peer_have_count_ = 0;
}

void PeerConnection::SetBitfield(std::span<const std::byte> bf) {
    peer_have_count_ = 0;
    for (std::size_t i = 0; i < peer_pieces_.size(); ++i) {
        const std::size_t byte_idx = i / 8U;
        if (byte_idx >= bf.size()) {
            peer_pieces_[i] = false;
            continue;
        }
        const auto mask = static_cast<std::uint8_t>(1U << (7U - (i % 8U)));
        const bool has = (std::to_integer<std::uint8_t>(bf[byte_idx]) & mask) != 0U;
        peer_pieces_[i] = has;
        if (has) {
            ++peer_have_count_;
        }
    }
}

void PeerConnection::SetPeerHasAll() {
    std::fill(peer_pieces_.begin(), peer_pieces_.end(), true);
    peer_have_count_ = peer_pieces_.size();
}

void PeerConnection::SetPeerHasNone() {
    std::fill(peer_pieces_.begin(), peer_pieces_.end(), false);
    peer_have_count_ = 0U;
}

void PeerConnection::SetPeerHasPiece(std::uint32_t piece_index) {
    if (piece_index < peer_pieces_.size() && !peer_pieces_[piece_index]) {
        peer_pieces_[piece_index] = true;
        ++peer_have_count_;
    }
}

bool PeerConnection::PeerHasPiece(std::uint32_t piece_index) const noexcept {
    return piece_index < peer_pieces_.size() && peer_pieces_[piece_index];
}

void PeerConnection::TickRates(double elapsed_sec) noexcept {
    if (elapsed_sec <= 0.0) {
        return;
    }
    const double inst_down = static_cast<double>(bytes_down_window_) / elapsed_sec;
    const double inst_up = static_cast<double>(bytes_up_window_) / elapsed_sec;
    ema_down_bps_ = ema_down_bps_ * 0.7 + inst_down * 0.3;
    ema_up_bps_ = ema_up_bps_ * 0.7 + inst_up * 0.3;
    bytes_down_window_ = 0;
    bytes_up_window_ = 0;
}

std::size_t PeerConnection::DesiredPipelineDepth() const noexcept {
    if (snubbed) {
        return 4U;
    }
    const auto scaled = static_cast<std::size_t>((ema_down_bps_ * 1.5) / 16384.0);
    return std::clamp<std::size_t>(scaled, 16U, 256U);
}

void PeerConnection::Close() noexcept {
    state_ = PeerState::Closing;
    transport_->Close();
}

} // namespace harbour
