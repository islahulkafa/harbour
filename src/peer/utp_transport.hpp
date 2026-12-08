#pragma once

#include <optional>
#include <vector>

#include "crypto/rc4.hpp"
#include "net/utp_manager.hpp"
#include "peer/peer_wire_transport.hpp"

namespace harbour {

class UtpTransport final : public PeerWireTransport {
public:
    UtpTransport(UtpManager& manager, UtpStreamId stream_id, Endpoint remote);
    ~UtpTransport() override;

    UtpTransport(const UtpTransport&) = delete;
    UtpTransport& operator=(const UtpTransport&) = delete;
    UtpTransport(UtpTransport&& other) noexcept;
    UtpTransport& operator=(UtpTransport&& other) noexcept;

    [[nodiscard]] TransportKind Kind() const noexcept override { return TransportKind::Utp; }
    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept override {
        return kInvalidSocket;
    }
    [[nodiscard]] Endpoint RemoteEndpoint() const noexcept override { return remote_; }
    [[nodiscard]] bool IsConnected() const noexcept override;
    [[nodiscard]] bool IsEncrypted() const noexcept override { return tx_cipher_.has_value(); }
    [[nodiscard]] bool HasPendingWrite() const noexcept override;

    void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept override;

    [[nodiscard]] Result<bool> StepConnect() override;
    [[nodiscard]] Result<IoTransfer> Send(std::span<const std::byte> data) override;
    [[nodiscard]] Result<IoTransfer> Recv(std::span<std::byte> buffer) override;
    void Close() noexcept override;

private:
    UtpManager* manager_{nullptr};
    UtpStreamId stream_id_{0};
    Endpoint remote_{};
    bool released_{false};
    std::optional<Rc4Cipher> tx_cipher_;
    std::optional<Rc4Cipher> rx_cipher_;
    std::vector<std::byte> encrypted_scratch_;
};

} // namespace harbour
