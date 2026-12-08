#include "net/utp_manager.hpp"

#include <algorithm>
#include <cstring>

namespace harbour {

namespace {

constexpr std::uint32_t kLocalRecvWindowBytes = 512U * 1024U;
constexpr std::size_t kMaxTxBufferBytes = 512U * 1024U;
constexpr std::size_t kMaxRxBufferBytes = 512U * 1024U;
constexpr std::uint32_t kMaxRtoMs = 8000U;
constexpr std::uint32_t kMaxRetransmits = 6U;

[[nodiscard]] std::uint64_t NowMicros(std::chrono::steady_clock::time_point now) noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count()
    );
}

[[nodiscard]] std::uint32_t NowMicros32(std::chrono::steady_clock::time_point now) noexcept {
    return static_cast<std::uint32_t>(NowMicros(now) & 0xFFFFFFFFULL);
}

[[nodiscard]] bool SeqLess(std::uint16_t a, std::uint16_t b) noexcept {
    return static_cast<std::int16_t>(a - b) < 0;
}

[[nodiscard]] bool SeqLessEq(std::uint16_t a, std::uint16_t b) noexcept {
    return static_cast<std::int16_t>(a - b) <= 0;
}

} // namespace

UtpManager::UtpManager(SendDatagramFn send_fn)
    : send_fn_(std::move(send_fn)) {}

UtpStreamId UtpManager::Connect(const Endpoint& remote) {
    const auto now = std::chrono::steady_clock::now();
    std::uint16_t recv_id = next_conn_id_;
    next_conn_id_ = static_cast<std::uint16_t>(next_conn_id_ + 2U);
    while (lookup_.contains(ConnKey{remote, recv_id})) {
        recv_id = next_conn_id_;
        next_conn_id_ = static_cast<std::uint16_t>(next_conn_id_ + 2U);
    }

    const UtpStreamId id = next_stream_id_++;
    Stream s;
    s.id = id;
    s.remote = remote;
    s.recv_id = recv_id;
    s.send_id = static_cast<std::uint16_t>(recv_id + 1U);
    s.state = UtpStreamState::SynSent;
    s.seq_nr = 1U;
    s.ack_nr = 0U;
    s.created_at = now;
    s.last_rx_at = now;

    // BEP 29: ST_SYN uses connection_id = recv_id
    UtpHeader syn{};
    syn.type = UtpPacketType::Syn;
    syn.connection_id = s.recv_id;
    syn.timestamp_us = NowMicros32(now);
    syn.timestamp_diff_us = 0U;
    syn.wnd_size = kLocalRecvWindowBytes;
    syn.seq_nr = s.seq_nr;
    syn.ack_nr = 0U;

    const auto pkt_bytes = EncodeUtpPacket(syn);
    if (send_fn_) {
        (void)send_fn_(pkt_bytes, remote);
    }

    s.in_flight.emplace(
        s.seq_nr,
        InFlightPacket{
            .seq_nr = s.seq_nr,
            .type = UtpPacketType::Syn,
            .payload = {},
            .sent_at = now,
            .retransmits = 0U
        }
    );
    s.seq_nr = static_cast<std::uint16_t>(s.seq_nr + 1U);

    lookup_.emplace(ConnKey{remote, s.recv_id}, id);
    streams_.emplace(id, std::move(s));
    return id;
}

void UtpManager::SendWirePacket(
    Stream& s,
    UtpPacketType type,
    std::uint16_t seq_nr,
    std::span<const std::byte> payload,
    std::chrono::steady_clock::time_point now
) {
    UtpHeader h{};
    h.type = type;
    h.connection_id = (type == UtpPacketType::Syn) ? s.recv_id : s.send_id;
    h.timestamp_us = NowMicros32(now);
    h.timestamp_diff_us = s.last_peer_timestamp_diff_us;
    const std::size_t used_rx = s.rx_buf.size();
    h.wnd_size = used_rx < kMaxRxBufferBytes
        ? static_cast<std::uint32_t>(kMaxRxBufferBytes - used_rx)
        : 0U;
    h.seq_nr = seq_nr;
    h.ack_nr = s.ack_nr;

    std::vector<std::uint8_t> sack;
    if (!s.ooo_rx.empty()) {
        sack = BuildSackBitmask(s);
    }
    const auto bytes = EncodeUtpPacket(h, sack, payload);
    if (send_fn_) {
        (void)send_fn_(bytes, s.remote);
    }
    if (type == UtpPacketType::State) {
        s.ack_dirty = false;
    }
}

std::vector<std::uint8_t> UtpManager::BuildSackBitmask(const Stream& s) const {
    if (s.ooo_rx.empty()) {
        return {};
    }
    std::vector<std::uint8_t> mask(4U, 0U);
    const std::uint16_t base = static_cast<std::uint16_t>(s.ack_nr + 2U);
    for (const auto& [seq, _] : s.ooo_rx) {
        const std::int16_t diff = static_cast<std::int16_t>(seq - base);
        if (diff >= 0 && diff < 32) {
            const std::size_t byte_idx = static_cast<std::size_t>(diff) / 8U;
            const std::uint8_t bit_idx = static_cast<std::uint8_t>(diff % 8);
            mask[byte_idx] |= static_cast<std::uint8_t>(1U << bit_idx);
        }
    }
    return mask;
}

void UtpManager::HandleDatagram(std::span<const std::byte> data, const Endpoint& from) {
    auto decoded = DecodeUtpPacket(data);
    if (!decoded) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const std::uint32_t now_us32 = NowMicros32(now);
    const UtpHeader& h = decoded->header;

    if (h.type == UtpPacketType::Syn) {
        const std::uint16_t local_recv_id = static_cast<std::uint16_t>(h.connection_id + 1U);
        if (const auto it = lookup_.find(ConnKey{from, local_recv_id}); it != lookup_.end()) {
            if (auto sit = streams_.find(it->second); sit != streams_.end()) {
                sit->second.last_peer_timestamp_diff_us = now_us32 - h.timestamp_us;
                SendWirePacket(sit->second, UtpPacketType::State, sit->second.seq_nr, {}, now);
            }
            return;
        }
        const UtpStreamId id = next_stream_id_++;
        Stream s;
        s.id = id;
        s.remote = from;
        s.recv_id = local_recv_id;
        s.send_id = h.connection_id;
        s.state = UtpStreamState::Connected;
        s.incoming = true;
        s.seq_nr = 1U;
        s.ack_nr = h.seq_nr;
        s.last_acked_nr = 0U;
        s.peer_wnd_size = h.wnd_size;
        s.last_peer_timestamp_diff_us = now_us32 - h.timestamp_us;
        s.created_at = now;
        s.last_rx_at = now;

        SendWirePacket(s, UtpPacketType::State, s.seq_nr, {}, now);
        lookup_.emplace(ConnKey{from, s.recv_id}, id);
        streams_.emplace(id, std::move(s));
        accepted_queue_.push_back(id);
        return;
    }

    const auto lit = lookup_.find(ConnKey{from, h.connection_id});
    if (lit == lookup_.end()) {
        return;
    }
    const auto sit = streams_.find(lit->second);
    if (sit == streams_.end()) {
        return;
    }
    Stream& s = sit->second;
    s.last_rx_at = now;
    s.last_peer_timestamp_diff_us = now_us32 - h.timestamp_us;
    s.peer_wnd_size = h.wnd_size;

    if (h.type == UtpPacketType::Reset) {
        s.state = UtpStreamState::Error;
        s.in_flight.clear();
        return;
    }

    ProcessAck(s, *decoded, now);

    if (s.state == UtpStreamState::SynSent &&
        (h.type == UtpPacketType::State || h.type == UtpPacketType::Data ||
         h.type == UtpPacketType::Fin)) {
        s.state = UtpStreamState::Connected;
        s.ack_nr = static_cast<std::uint16_t>(h.seq_nr - 1U);
    }

    if (h.type == UtpPacketType::Data || h.type == UtpPacketType::Fin) {
        const std::int16_t diff = static_cast<std::int16_t>(h.seq_nr - s.ack_nr);
        if (diff > 0 && diff <= 256) {
            if (!s.ooo_rx.contains(h.seq_nr)) {
                s.ooo_rx.emplace(
                    h.seq_nr,
                    std::vector<std::byte>(decoded->payload.begin(), decoded->payload.end())
                );
            }
            if (h.type == UtpPacketType::Fin) {
                s.remote_fin_received = true;
                s.remote_fin_seq = h.seq_nr;
            }
            DeliverOrdered(s);
        }
        s.ack_dirty = true;
        SendWirePacket(s, UtpPacketType::State, s.seq_nr, {}, now);
    }

    FlushTx(s, now);
}

void UtpManager::ProcessAck(
    Stream& s,
    const UtpDecodedPacket& pkt,
    std::chrono::steady_clock::time_point now
) {
    const std::uint16_t ack = pkt.header.ack_nr;
    std::uint32_t acked_bytes = 0U;
    bool removed_any = false;

    for (auto it = s.in_flight.begin(); it != s.in_flight.end();) {
        if (SeqLessEq(it->first, ack)) {
            acked_bytes += static_cast<std::uint32_t>(it->second.payload.size());
            it = s.in_flight.erase(it);
            removed_any = true;
        } else {
            ++it;
        }
    }

    if (removed_any) {
        s.last_acked_nr = ack;
        s.dup_acks = 0U;
        s.rto_ms = 500U;
        if (acked_bytes > 0U && pkt.header.timestamp_diff_us != 0U) {
            s.ledbat.OnBytesAcked(acked_bytes, pkt.header.timestamp_diff_us, NowMicros(now));
        }
    } else if (!s.in_flight.empty() && ack == s.last_acked_nr &&
               pkt.header.type == UtpPacketType::State) {
        ++s.dup_acks;
        if (s.dup_acks == 3U) {
            auto oldest = s.in_flight.begin();
            if (oldest != s.in_flight.end()) {
                s.ledbat.OnPacketLoss();
                oldest->second.sent_at = now;
                ++oldest->second.retransmits;
                SendWirePacket(
                    s,
                    oldest->second.type,
                    oldest->second.seq_nr,
                    oldest->second.payload,
                    now
                );
            }
        }
    }

    if (!pkt.sack_bitmask.empty() && !s.in_flight.empty()) {
        const std::uint16_t sack_base = static_cast<std::uint16_t>(ack + 2U);
        std::uint16_t highest_sacked = ack;
        bool has_sack = false;
        for (std::size_t byte_i = 0; byte_i < pkt.sack_bitmask.size(); ++byte_i) {
            for (std::uint8_t bit = 0; bit < 8U; ++bit) {
                if ((pkt.sack_bitmask[byte_i] & static_cast<std::uint8_t>(1U << bit)) != 0U) {
                    const std::uint16_t seq =
                        static_cast<std::uint16_t>(sack_base + byte_i * 8U + bit);
                    s.in_flight.erase(seq);
                    if (!has_sack || SeqLess(highest_sacked, seq)) {
                        highest_sacked = seq;
                        has_sack = true;
                    }
                }
            }
        }
        if (has_sack) {
            for (auto& [seq, pkt_flight] : s.in_flight) {
                if (SeqLess(seq, highest_sacked) &&
                    now - pkt_flight.sent_at >= std::chrono::milliseconds(50)) {
                    pkt_flight.sent_at = now;
                    ++pkt_flight.retransmits;
                    SendWirePacket(s, pkt_flight.type, pkt_flight.seq_nr, pkt_flight.payload, now);
                }
            }
        }
    }

    if (s.state == UtpStreamState::FinSent && s.in_flight.empty() && s.tx_buf.empty()) {
        s.state = UtpStreamState::Closed;
    }
}

void UtpManager::DeliverOrdered(Stream& s) {
    while (true) {
        const std::uint16_t next_seq = static_cast<std::uint16_t>(s.ack_nr + 1U);
        const auto it = s.ooo_rx.find(next_seq);
        if (it == s.ooo_rx.end()) {
            break;
        }
        s.rx_buf.insert(s.rx_buf.end(), it->second.begin(), it->second.end());
        s.ack_nr = next_seq;
        s.ooo_rx.erase(it);
        if (s.remote_fin_received && next_seq == s.remote_fin_seq) {
            if (s.state == UtpStreamState::Connected) {
                s.state = UtpStreamState::Closed;
            }
        }
    }
}

void UtpManager::FlushTx(Stream& s, std::chrono::steady_clock::time_point now) {
    if (s.state != UtpStreamState::Connected && s.state != UtpStreamState::FinSent) {
        return;
    }

    std::size_t in_flight_bytes = 0;
    for (const auto& [_, pkt] : s.in_flight) {
        in_flight_bytes += pkt.payload.size();
    }
    const std::size_t wnd = std::min<std::size_t>(
        s.ledbat.CwndBytes(),
        std::max<std::uint32_t>(kUtpMaxPayload, s.peer_wnd_size)
    );

    while (!s.tx_buf.empty() && in_flight_bytes < wnd) {
        const std::size_t avail = wnd - in_flight_bytes;
        const std::size_t chunk_len = std::min({s.tx_buf.size(), kUtpMaxPayload, avail});
        if (chunk_len == 0U) {
            break;
        }
        std::vector<std::byte> payload(chunk_len);
        for (std::size_t i = 0; i < chunk_len; ++i) {
            payload[i] = s.tx_buf.front();
            s.tx_buf.pop_front();
        }
        const std::uint16_t seq = s.seq_nr;
        s.seq_nr = static_cast<std::uint16_t>(s.seq_nr + 1U);
        SendWirePacket(s, UtpPacketType::Data, seq, payload, now);
        in_flight_bytes += payload.size();
        s.in_flight.emplace(
            seq,
            InFlightPacket{
                .seq_nr = seq,
                .type = UtpPacketType::Data,
                .payload = std::move(payload),
                .sent_at = now,
                .retransmits = 0U
            }
        );
    }

    if (s.state == UtpStreamState::FinSent && s.tx_buf.empty()) {
        bool fin_in_flight = false;
        for (const auto& [_, pkt] : s.in_flight) {
            if (pkt.type == UtpPacketType::Fin) {
                fin_in_flight = true;
                break;
            }
        }
        if (!fin_in_flight) {
            const std::uint16_t seq = s.seq_nr;
            s.seq_nr = static_cast<std::uint16_t>(s.seq_nr + 1U);
            SendWirePacket(s, UtpPacketType::Fin, seq, {}, now);
            s.in_flight.emplace(
                seq,
                InFlightPacket{
                    .seq_nr = seq,
                    .type = UtpPacketType::Fin,
                    .payload = {},
                    .sent_at = now,
                    .retransmits = 0U
                }
            );
        }
    }
}

void UtpManager::Tick(std::chrono::steady_clock::time_point now) {
    std::vector<UtpStreamId> to_erase;
    for (auto& [id, s] : streams_) {
        if (s.state == UtpStreamState::Error || s.state == UtpStreamState::Closed) {
            if (s.released_by_transport && s.rx_buf.empty()) {
                to_erase.push_back(id);
            }
            continue;
        }

        if (s.state == UtpStreamState::SynSent &&
            now - s.created_at >= std::chrono::milliseconds(3000)) {
            s.state = UtpStreamState::Error;
            s.in_flight.clear();
            continue;
        }

        for (auto& [_, pkt] : s.in_flight) {
            if (now - pkt.sent_at >= std::chrono::milliseconds(s.rto_ms)) {
                if (pkt.retransmits >= kMaxRetransmits) {
                    s.state = UtpStreamState::Error;
                    s.in_flight.clear();
                    break;
                }
                s.ledbat.OnPacketLoss();
                s.rto_ms = std::min(kMaxRtoMs, s.rto_ms * 2U);
                pkt.sent_at = now;
                ++pkt.retransmits;
                SendWirePacket(s, pkt.type, pkt.seq_nr, pkt.payload, now);
            }
        }

        if (s.state == UtpStreamState::Connected || s.state == UtpStreamState::FinSent) {
            FlushTx(s, now);
            if (s.ack_dirty) {
                SendWirePacket(s, UtpPacketType::State, s.seq_nr, {}, now);
            }
        }
    }

    for (UtpStreamId id : to_erase) {
        const auto it = streams_.find(id);
        if (it != streams_.end()) {
            lookup_.erase(ConnKey{it->second.remote, it->second.recv_id});
            streams_.erase(it);
        }
    }
}

std::vector<UtpStreamId> UtpManager::PopAccepted() {
    std::vector<UtpStreamId> out;
    while (!accepted_queue_.empty()) {
        out.push_back(accepted_queue_.front());
        accepted_queue_.pop_front();
    }
    return out;
}

UtpStreamState UtpManager::State(UtpStreamId id) const noexcept {
    const auto it = streams_.find(id);
    return it == streams_.end() ? UtpStreamState::Error : it->second.state;
}

Endpoint UtpManager::RemoteEndpoint(UtpStreamId id) const noexcept {
    const auto it = streams_.find(id);
    return it == streams_.end() ? Endpoint{} : it->second.remote;
}

bool UtpManager::HasPendingWrite(UtpStreamId id) const noexcept {
    const auto it = streams_.find(id);
    if (it == streams_.end()) {
        return false;
    }
    return !it->second.tx_buf.empty() || !it->second.in_flight.empty();
}

bool UtpManager::HasReadableData(UtpStreamId id) const noexcept {
    const auto it = streams_.find(id);
    return it != streams_.end() && !it->second.rx_buf.empty();
}

bool UtpManager::HasActiveStreams() const noexcept {
    for (const auto& [_, s] : streams_) {
        if (!s.tx_buf.empty() || !s.rx_buf.empty() || !s.in_flight.empty() ||
            s.state == UtpStreamState::SynSent) {
            return true;
        }
    }
    return false;
}

std::chrono::milliseconds UtpManager::SuggestedPollTimeout() const noexcept {
    bool has_timers = false;
    for (const auto& [_, s] : streams_) {
        if (!s.tx_buf.empty() || !s.rx_buf.empty() || s.ack_dirty) {
            return std::chrono::milliseconds(2);
        }
        if (!s.in_flight.empty() || s.state == UtpStreamState::SynSent) {
            has_timers = true;
        }
    }
    return has_timers ? std::chrono::milliseconds(25) : std::chrono::milliseconds(100);
}

Result<IoTransfer> UtpManager::Send(UtpStreamId id, std::span<const std::byte> data) {
    const auto it = streams_.find(id);
    if (it == streams_.end()) {
        return MakeError(ErrorCode::NotFound, "uTP stream not found");
    }
    Stream& s = it->second;
    if (s.state == UtpStreamState::Error || s.state == UtpStreamState::Closed ||
        s.state == UtpStreamState::FinSent) {
        return MakeError(ErrorCode::NetworkError, "uTP stream is closed");
    }
    if (s.state == UtpStreamState::SynSent) {
        return IoTransfer{.bytes = 0U, .would_block = true, .closed = false};
    }

    const std::size_t space =
        s.tx_buf.size() < kMaxTxBufferBytes ? (kMaxTxBufferBytes - s.tx_buf.size()) : 0U;
    if (space == 0U && !data.empty()) {
        return IoTransfer{.bytes = 0U, .would_block = true, .closed = false};
    }
    const std::size_t accepted = std::min(space, data.size());
    s.tx_buf.insert(
        s.tx_buf.end(),
        data.begin(),
        data.begin() + static_cast<std::ptrdiff_t>(accepted)
    );
    FlushTx(s, std::chrono::steady_clock::now());
    return IoTransfer{.bytes = accepted, .would_block = false, .closed = false};
}

Result<IoTransfer> UtpManager::Recv(UtpStreamId id, std::span<std::byte> buffer) {
    const auto it = streams_.find(id);
    if (it == streams_.end()) {
        return MakeError(ErrorCode::NotFound, "uTP stream not found");
    }
    Stream& s = it->second;
    if (!s.rx_buf.empty() && !buffer.empty()) {
        const std::size_t n = std::min(buffer.size(), s.rx_buf.size());
        for (std::size_t i = 0; i < n; ++i) {
            buffer[i] = s.rx_buf.front();
            s.rx_buf.pop_front();
        }
        return IoTransfer{.bytes = n, .would_block = false, .closed = false};
    }
    if (s.state == UtpStreamState::Error) {
        return MakeError(ErrorCode::NetworkError, "uTP stream reset or timed out");
    }
    if (s.state == UtpStreamState::Closed || s.remote_fin_received) {
        return IoTransfer{.bytes = 0U, .would_block = false, .closed = true};
    }
    return IoTransfer{.bytes = 0U, .would_block = true, .closed = false};
}

void UtpManager::Close(UtpStreamId id) {
    const auto it = streams_.find(id);
    if (it == streams_.end()) {
        return;
    }
    Stream& s = it->second;
    if (s.state == UtpStreamState::Connected) {
        s.state = UtpStreamState::FinSent;
        FlushTx(s, std::chrono::steady_clock::now());
    } else if (s.state == UtpStreamState::SynSent) {
        SendWirePacket(s, UtpPacketType::Reset, s.seq_nr, {}, std::chrono::steady_clock::now());
        s.state = UtpStreamState::Closed;
    }
}

void UtpManager::Release(UtpStreamId id) {
    const auto it = streams_.find(id);
    if (it == streams_.end()) {
        return;
    }
    Close(id);
    it->second.released_by_transport = true;
}

} // namespace harbour
