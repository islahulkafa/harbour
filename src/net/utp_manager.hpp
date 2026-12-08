#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "crypto/error.hpp"
#include "net/utp_codec.hpp"
#include "platform/endpoint.hpp"
#include "platform/socket.hpp"

namespace harbour {

using UtpStreamId = std::uint64_t;

enum class UtpStreamState : std::uint8_t {
    SynSent,
    Connected,
    FinSent,
    Closed,
    Error
};

class UtpManager {
public:
    using SendDatagramFn = std::function<bool(std::span<const std::byte>, const Endpoint&)>;

    explicit UtpManager(SendDatagramFn send_fn);

    [[nodiscard]] UtpStreamId Connect(const Endpoint& remote);
    void HandleDatagram(std::span<const std::byte> data, const Endpoint& from);
    void Tick(std::chrono::steady_clock::time_point now);

    [[nodiscard]] std::vector<UtpStreamId> PopAccepted();

    [[nodiscard]] UtpStreamState State(UtpStreamId id) const noexcept;
    [[nodiscard]] Endpoint RemoteEndpoint(UtpStreamId id) const noexcept;
    [[nodiscard]] bool HasPendingWrite(UtpStreamId id) const noexcept;
    [[nodiscard]] bool HasReadableData(UtpStreamId id) const noexcept;
    [[nodiscard]] bool HasActiveStreams() const noexcept;
    [[nodiscard]] std::chrono::milliseconds SuggestedPollTimeout() const noexcept;

    [[nodiscard]] Result<IoTransfer> Send(UtpStreamId id, std::span<const std::byte> data);
    [[nodiscard]] Result<IoTransfer> Recv(UtpStreamId id, std::span<std::byte> buffer);
    void Close(UtpStreamId id);
    void Release(UtpStreamId id);

private:
    struct InFlightPacket {
        std::uint16_t seq_nr{0};
        UtpPacketType type{UtpPacketType::Data};
        std::vector<std::byte> payload;
        std::chrono::steady_clock::time_point sent_at{};
        std::uint32_t retransmits{0};
    };

    struct Stream {
        UtpStreamId id{0};
        Endpoint remote;
        std::uint16_t recv_id{0};
        std::uint16_t send_id{0};
        UtpStreamState state{UtpStreamState::SynSent};
        bool incoming{false};
        bool released_by_transport{false};
        bool remote_fin_received{false};
        std::uint16_t remote_fin_seq{0};

        std::uint16_t seq_nr{1};
        std::uint16_t ack_nr{0};
        std::uint16_t last_acked_nr{0};
        std::uint32_t dup_acks{0};
        std::uint32_t peer_wnd_size{262144U};
        std::uint32_t last_peer_timestamp_diff_us{0};
        std::uint32_t rto_ms{500U};
        bool ack_dirty{false};

        LedbatController ledbat;
        std::deque<std::byte> tx_buf;
        std::deque<std::byte> rx_buf;
        std::map<std::uint16_t, std::vector<std::byte>> ooo_rx;
        std::map<std::uint16_t, InFlightPacket> in_flight;

        std::chrono::steady_clock::time_point created_at{std::chrono::steady_clock::now()};
        std::chrono::steady_clock::time_point last_rx_at{std::chrono::steady_clock::now()};
    };

    struct ConnKey {
        Endpoint remote;
        std::uint16_t recv_id{0};

        [[nodiscard]] bool operator==(const ConnKey&) const = default;
        [[nodiscard]] auto operator<=>(const ConnKey&) const = default;
    };

    void SendWirePacket(
        Stream& s,
        UtpPacketType type,
        std::uint16_t seq_nr,
        std::span<const std::byte> payload,
        std::chrono::steady_clock::time_point now
    );
    void FlushTx(Stream& s, std::chrono::steady_clock::time_point now);
    void ProcessAck(Stream& s, const UtpDecodedPacket& pkt, std::chrono::steady_clock::time_point now);
    void DeliverOrdered(Stream& s);
    [[nodiscard]] std::vector<std::uint8_t> BuildSackBitmask(const Stream& s) const;

    SendDatagramFn send_fn_;
    UtpStreamId next_stream_id_{1};
    std::uint16_t next_conn_id_{100};
    std::unordered_map<UtpStreamId, Stream> streams_;
    std::map<ConnKey, UtpStreamId> lookup_;
    std::deque<UtpStreamId> accepted_queue_;
};

} // namespace harbour
