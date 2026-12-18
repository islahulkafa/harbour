#pragma once

#include <cstddef>
#include <span>

#include "crypto/error.hpp"
#include "crypto/rc4.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"

namespace harbour {

enum class TransportKind : std::uint8_t { Tcp = 0, Utp = 1, Socks5Tcp = 2, HttpProxyTcp = 3 };

class PeerWireTransport {
public:
    virtual ~PeerWireTransport() = default;

    [[nodiscard]] virtual TransportKind Kind() const noexcept = 0;
    [[nodiscard]] virtual NativeSocketHandle NativeHandle() const noexcept = 0;
    [[nodiscard]] virtual Endpoint RemoteEndpoint() const noexcept = 0;
    [[nodiscard]] virtual bool IsConnected() const noexcept = 0;
    [[nodiscard]] virtual bool IsEncrypted() const noexcept = 0;
    [[nodiscard]] virtual bool HasPendingWrite() const noexcept = 0;
    [[nodiscard]] virtual PollEvents ConnectingPollEvents() const noexcept {
        return PollEvents::Write;
    }
    virtual void EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept = 0;

    [[nodiscard]] virtual Result<bool> StepConnect() = 0;
    [[nodiscard]] virtual Result<IoTransfer> Send(std::span<const std::byte> data) = 0;
    [[nodiscard]] virtual Result<IoTransfer> Recv(std::span<std::byte> buffer) = 0;
    virtual void Close() noexcept = 0;
};

} // namespace harbour
