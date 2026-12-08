#pragma once

#include <cstddef>
#include <span>

#include "crypto/error.hpp"
#include "crypto/rc4.hpp"
#include "platform/endpoint.hpp"
#include "platform/socket.hpp"

namespace harbour {

class PeerWireTransport {
public:
    virtual ~PeerWireTransport() = default;

    [[nodiscard]] virtual NativeSocketHandle NativeHandle() const noexcept = 0;
    [[nodiscard]] virtual Endpoint RemoteEndpoint() const noexcept = 0;
    [[nodiscard]] virtual bool IsConnected() const noexcept = 0;
    [[nodiscard]] virtual bool IsEncrypted() const noexcept = 0;
    [[nodiscard]] virtual bool HasPendingWrite() const noexcept = 0;
    virtual void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept = 0;

    [[nodiscard]] virtual Result<bool> StepConnect() = 0;
    [[nodiscard]] virtual Result<IoTransfer> Send(std::span<const std::byte> data) = 0;
    [[nodiscard]] virtual Result<IoTransfer> Recv(std::span<std::byte> buffer) = 0;
    virtual void Close() noexcept = 0;
};

} // namespace harbour
