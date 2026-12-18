#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "crypto/rc4.hpp"
#include "peer/peer_wire_transport.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "session/settings.hpp"

namespace harbour {

class HttpProxyTransport final : public PeerWireTransport {
public:
    enum class Stage : std::uint8_t {
        TcpConnecting = 0,
        SendConnect = 1,
        RecvConnect = 2,
        Ready = 3,
        Closed = 4
    };

    HttpProxyTransport(NativeSocket proxy_socket, Endpoint remote_target, std::string username,
                       std::string password);

    [[nodiscard]] static Result<HttpProxyTransport> ConnectNonBlocking(const ProxySettings& proxy,
                                                                       Endpoint remote_target);

    [[nodiscard]] TransportKind Kind() const noexcept override {
        return TransportKind::HttpProxyTcp;
    }
    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept override;
    [[nodiscard]] Endpoint RemoteEndpoint() const noexcept override { return remote_; }
    [[nodiscard]] bool IsConnected() const noexcept override { return stage_ == Stage::Ready; }
    [[nodiscard]] bool IsEncrypted() const noexcept override { return tx_cipher_.has_value(); }
    [[nodiscard]] bool HasPendingWrite() const noexcept override {
        return !encrypted_scratch_.empty();
    }
    [[nodiscard]] PollEvents ConnectingPollEvents() const noexcept override;

    void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept override;

    [[nodiscard]] Result<bool> StepConnect() override;
    [[nodiscard]] Result<IoTransfer> Send(std::span<const std::byte> data) override;
    [[nodiscard]] Result<IoTransfer> Recv(std::span<std::byte> buffer) override;
    void Close() noexcept override;

    [[nodiscard]] Stage CurrentStage() const noexcept { return stage_; }

private:
    [[nodiscard]] Result<bool> PumpControlTx(Stage next_stage);
    [[nodiscard]] Result<bool> PumpControlRx();

    NativeSocket socket_;
    Endpoint remote_;
    std::string username_;
    std::string password_;
    Stage stage_{Stage::TcpConnecting};
    std::vector<std::byte> ctrl_tx_;
    std::vector<std::byte> ctrl_rx_;
    std::optional<Rc4Cipher> tx_cipher_;
    std::optional<Rc4Cipher> rx_cipher_;
    std::vector<std::byte> encrypted_scratch_;
};

} // namespace harbour
