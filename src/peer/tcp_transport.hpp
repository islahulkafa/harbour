#pragma once

#include <optional>
#include <vector>

#include "crypto/rc4.hpp"
#include "peer/peer_wire_transport.hpp"

namespace harbour {

class TcpTransport final : public PeerWireTransport {
public:
    TcpTransport(NativeSocket socket, Endpoint remote, bool connected);

    [[nodiscard]] static Result<TcpTransport>
    ConnectNonBlocking(const Endpoint& remote,
                       const std::optional<IpAddress>& bind_ip = std::nullopt);

    [[nodiscard]] TransportKind Kind() const noexcept override { return TransportKind::Tcp; }
    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept override;
    [[nodiscard]] Endpoint RemoteEndpoint() const noexcept override { return remote_; }
    [[nodiscard]] bool IsConnected() const noexcept override { return connected_; }
    [[nodiscard]] bool IsEncrypted() const noexcept override { return tx_cipher_.has_value(); }
    [[nodiscard]] bool HasPendingWrite() const noexcept override {
        return !encrypted_scratch_.empty();
    }

    void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept override;

    [[nodiscard]] Result<bool> StepConnect() override;
    [[nodiscard]] Result<IoTransfer> Send(std::span<const std::byte> data) override;
    [[nodiscard]] Result<IoTransfer> Recv(std::span<std::byte> buffer) override;
    void Close() noexcept override;

private:
    NativeSocket socket_;
    Endpoint remote_;
    bool connected_{false};
    std::optional<Rc4Cipher> tx_cipher_;
    std::optional<Rc4Cipher> rx_cipher_;
    std::vector<std::byte> encrypted_scratch_;
};

} // namespace harbour
