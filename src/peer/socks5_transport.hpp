#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "crypto/rc4.hpp"
#include "peer/peer_wire_transport.hpp"
#include "session/settings.hpp"

namespace harbour {

class Socks5Transport final : public PeerWireTransport {
public:
    [[nodiscard]] static Result<Socks5Transport> ConnectNonBlocking(const ProxySettings& proxy,
                                                                    const Endpoint& remote);

    [[nodiscard]] TransportKind Kind() const noexcept override { return TransportKind::Socks5Tcp; }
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

private:
    enum class Stage {
        TcpConnecting,
        SendGreeting,
        RecvGreeting,
        SendAuth,
        RecvAuth,
        SendConnect,
        RecvConnect,
        Ready,
        Closed
    };

    Socks5Transport(NativeSocket socket, Endpoint remote, bool tcp_connected, std::string username,
                    std::string password);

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
