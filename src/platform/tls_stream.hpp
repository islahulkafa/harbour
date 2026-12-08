#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string>

#include "crypto/error.hpp"
#include "platform/socket.hpp"

namespace harbour {

enum class TlsStepStatus { Established, WantRead, WantWrite };

class TlsClientStream {
public:
    TlsClientStream() = default;
    ~TlsClientStream() noexcept;

    TlsClientStream(const TlsClientStream&) = delete;
    TlsClientStream& operator=(const TlsClientStream&) = delete;
    TlsClientStream(TlsClientStream&&) noexcept;
    TlsClientStream& operator=(TlsClientStream&&) noexcept;

    [[nodiscard]] static Result<TlsClientStream> Create(NativeSocket socket,
                                                        std::string target_host);

    [[nodiscard]] Result<TlsStepStatus> StepHandshake();
    [[nodiscard]] Result<IoTransfer> Send(std::span<const std::byte> plaintext);
    [[nodiscard]] Result<IoTransfer> Recv(std::span<std::byte> plaintext_out);

    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept;
    [[nodiscard]] bool IsEstablished() const noexcept;
    void Close() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace harbour
