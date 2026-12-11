#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>

#include "crypto/error.hpp"
#include "platform/endpoint.hpp"

namespace harbour {

using NativeSocketHandle = std::uintptr_t;
inline constexpr NativeSocketHandle kInvalidSocket = std::numeric_limits<NativeSocketHandle>::max();

struct IoTransfer {
    std::size_t bytes{0};
    bool would_block{false};
    bool closed{false};
};

class NativeSocket {
public:
    NativeSocket() noexcept = default;
    explicit NativeSocket(NativeSocketHandle handle) noexcept : handle_(handle) {}
    ~NativeSocket() noexcept;

    NativeSocket(const NativeSocket&) = delete;
    NativeSocket& operator=(const NativeSocket&) = delete;
    NativeSocket(NativeSocket&& other) noexcept;
    NativeSocket& operator=(NativeSocket&& other) noexcept;

    [[nodiscard]] static Result<NativeSocket> CreateTcp(bool ipv6 = false);
    [[nodiscard]] static Result<NativeSocket> CreateUdp(bool ipv6 = false);

    [[nodiscard]] bool IsValid() const noexcept { return handle_ != kInvalidSocket; }
    [[nodiscard]] NativeSocketHandle NativeHandle() const noexcept { return handle_; }

    void Close() noexcept;

    [[nodiscard]] Result<void> SetNonBlocking(bool enabled);
    [[nodiscard]] Result<void> SetReuseAddr(bool enabled);
    [[nodiscard]] Result<void> SetIpv6Only(bool enabled);
    [[nodiscard]] Result<void> JoinMulticastV4(const IpAddress& group);
    [[nodiscard]] Result<void> JoinMulticastV6(const IpAddress& group);
    [[nodiscard]] Result<void> Bind(const Endpoint& endpoint);
    [[nodiscard]] Result<void> Listen(int backlog = 128);
    [[nodiscard]] Result<std::optional<std::pair<NativeSocket, Endpoint>>> Accept();
    [[nodiscard]] Result<bool> Connect(const Endpoint& endpoint);

    [[nodiscard]] Result<IoTransfer> Send(std::span<const std::byte> data);
    [[nodiscard]] Result<IoTransfer> Recv(std::span<std::byte> buffer);
    [[nodiscard]] Result<std::size_t> SendTo(std::span<const std::byte> data,
                                             const Endpoint& destination);
    [[nodiscard]] Result<std::optional<std::pair<std::size_t, Endpoint>>>
    RecvFrom(std::span<std::byte> buffer);

    [[nodiscard]] Result<Endpoint> LocalEndpoint() const;
    [[nodiscard]] Result<int> GetSocketError() const;

private:
    NativeSocketHandle handle_{kInvalidSocket};
};

} // namespace harbour
