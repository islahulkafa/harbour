#include "platform/socket.hpp"

#include <cstring>
#include <format>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace harbour {

namespace {

[[nodiscard]] int FillSockAddr(const Endpoint& ep, sockaddr_storage& ss) noexcept {
    std::memset(&ss, 0, sizeof(ss));
    if (ep.ip.IsV4()) {
        auto* sa = reinterpret_cast<sockaddr_in*>(&ss);
        sa->sin_family = AF_INET;
        sa->sin_port = htons(ep.port);
        std::memcpy(&sa->sin_addr, ep.ip.AsV4().data(), 4);
        return sizeof(sockaddr_in);
    }
    auto* sa6 = reinterpret_cast<sockaddr_in6*>(&ss);
    sa6->sin6_family = AF_INET6;
    sa6->sin6_port = htons(ep.port);
    std::memcpy(&sa6->sin6_addr, ep.ip.AsV6().data(), 16);
    return sizeof(sockaddr_in6);
}

[[nodiscard]] std::optional<Endpoint> FromSockAddr(const sockaddr_storage& ss) noexcept {
    if (ss.ss_family == AF_INET) {
        const auto* sa = reinterpret_cast<const sockaddr_in*>(&ss);
        IpAddress::V4Bytes bytes{};
        std::memcpy(bytes.data(), &sa->sin_addr, 4);
        return Endpoint{IpAddress(bytes), ntohs(sa->sin_port)};
    }
    if (ss.ss_family == AF_INET6) {
        const auto* sa6 = reinterpret_cast<const sockaddr_in6*>(&ss);
        IpAddress::V6Bytes bytes{};
        std::memcpy(bytes.data(), &sa6->sin6_addr, 16);
        return Endpoint{IpAddress(bytes), ntohs(sa6->sin6_port)};
    }
    return std::nullopt;
}

[[nodiscard]] bool IsWouldBlock(int err) noexcept {
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}

} // namespace

NativeSocket::~NativeSocket() noexcept { Close(); }

NativeSocket::NativeSocket(NativeSocket&& other) noexcept
    : handle_(std::exchange(other.handle_, kInvalidSocket)) {}

NativeSocket& NativeSocket::operator=(NativeSocket&& other) noexcept {
    if (this != &other) {
        Close();
        handle_ = std::exchange(other.handle_, kInvalidSocket);
    }
    return *this;
}

void NativeSocket::Close() noexcept {
    if (handle_ != kInvalidSocket) {
        closesocket(static_cast<SOCKET>(handle_));
        handle_ = kInvalidSocket;
    }
}

Result<NativeSocket> NativeSocket::CreateTcp(bool ipv6) {
    EnsureSocketRuntime();
    const SOCKET s = socket(ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("Failed to create TCP socket (WSA {})", WSAGetLastError()));
    }
    if (ipv6) {
        DWORD v6_only = 1;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6_only),
                   sizeof(v6_only));
    }
    return NativeSocket(static_cast<NativeSocketHandle>(s));
}

Result<NativeSocket> NativeSocket::CreateUdp(bool ipv6) {
    EnsureSocketRuntime();
    const SOCKET s = socket(ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("Failed to create UDP socket (WSA {})", WSAGetLastError()));
    }
    if (ipv6) {
        DWORD v6_only = 1;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6_only),
                   sizeof(v6_only));
    }
    return NativeSocket(static_cast<NativeSocketHandle>(s));
}

Result<void> NativeSocket::SetNonBlocking(bool enabled) {
    u_long mode = enabled ? 1UL : 0UL;
    if (ioctlsocket(static_cast<SOCKET>(handle_), FIONBIO, &mode) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("ioctlsocket(FIONBIO) failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::SetIpv6Only(bool enabled) {
    DWORD v6_only = enabled ? 1 : 0;
    if (setsockopt(static_cast<SOCKET>(handle_), IPPROTO_IPV6, IPV6_V6ONLY,
                   reinterpret_cast<const char*>(&v6_only), sizeof(v6_only)) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("setsockopt(IPV6_V6ONLY) failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::SetReuseAddr(bool enabled) {
    BOOL val = enabled ? TRUE : FALSE;
    if (setsockopt(static_cast<SOCKET>(handle_), SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&val), sizeof(val)) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("SO_REUSEADDR failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::JoinMulticastV4(const IpAddress& group) {
    if (!group.IsV4()) {
        return MakeError(ErrorCode::InvalidArgument, "Multicast group must be IPv4");
    }
    ip_mreq mreq{};
    std::memcpy(&mreq.imr_multiaddr, group.AsV4().data(), 4);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(static_cast<SOCKET>(handle_), IPPROTO_IP, IP_ADD_MEMBERSHIP,
                   reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("IP_ADD_MEMBERSHIP failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::JoinMulticastV6(const IpAddress& group) {
    if (!group.IsV6()) {
        return MakeError(ErrorCode::InvalidArgument, "Multicast group must be IPv6");
    }
    ipv6_mreq mreq{};
    std::memcpy(&mreq.ipv6mr_multiaddr, group.AsV6().data(), 16);
    mreq.ipv6mr_interface = 0;
    if (setsockopt(static_cast<SOCKET>(handle_), IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP,
                   reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("IPV6_ADD_MEMBERSHIP failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::Bind(const Endpoint& endpoint) {
    sockaddr_storage ss{};
    const int len = FillSockAddr(endpoint, ss);
    if (bind(static_cast<SOCKET>(handle_), reinterpret_cast<const sockaddr*>(&ss), len) ==
        SOCKET_ERROR) {
        return MakeError(
            ErrorCode::NetworkError,
            std::format("bind({}) failed (WSA {})", endpoint.ToString(), WSAGetLastError()));
    }
    return {};
}

Result<void> NativeSocket::Listen(int backlog) {
    if (listen(static_cast<SOCKET>(handle_), backlog) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("listen failed (WSA {})", WSAGetLastError()));
    }
    return {};
}

Result<std::optional<std::pair<NativeSocket, Endpoint>>> NativeSocket::Accept() {
    sockaddr_storage ss{};
    int len = sizeof(ss);
    const SOCKET client =
        accept(static_cast<SOCKET>(handle_), reinterpret_cast<sockaddr*>(&ss), &len);
    if (client == INVALID_SOCKET) {
        const int err = WSAGetLastError();
        if (IsWouldBlock(err)) {
            return std::optional<std::pair<NativeSocket, Endpoint>>{std::nullopt};
        }
        return MakeError(ErrorCode::NetworkError, std::format("accept failed (WSA {})", err));
    }
    const auto ep = FromSockAddr(ss);
    if (!ep) {
        closesocket(client);
        return MakeError(ErrorCode::NetworkError, "Accepted unknown address family");
    }
    return std::optional<std::pair<NativeSocket, Endpoint>>{std::pair<NativeSocket, Endpoint>{
        NativeSocket(static_cast<NativeSocketHandle>(client)), *ep}};
}

Result<bool> NativeSocket::Connect(const Endpoint& endpoint) {
    sockaddr_storage ss{};
    const int len = FillSockAddr(endpoint, ss);
    if (connect(static_cast<SOCKET>(handle_), reinterpret_cast<const sockaddr*>(&ss), len) == 0) {
        return true;
    }
    const int err = WSAGetLastError();
    if (IsWouldBlock(err)) {
        return false;
    }
    return MakeError(ErrorCode::NetworkError,
                     std::format("connect({}) failed (WSA {})", endpoint.ToString(), err));
}

Result<IoTransfer> NativeSocket::Send(std::span<const std::byte> data) {
    if (data.empty()) {
        return IoTransfer{};
    }
    const int sent = send(static_cast<SOCKET>(handle_), reinterpret_cast<const char*>(data.data()),
                          static_cast<int>(data.size()), 0);
    if (sent == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (IsWouldBlock(err)) {
            return IoTransfer{.bytes = 0, .would_block = true, .closed = false};
        }
        return MakeError(ErrorCode::NetworkError, std::format("send failed (WSA {})", err));
    }
    return IoTransfer{
        .bytes = static_cast<std::size_t>(sent), .would_block = false, .closed = false};
}

Result<IoTransfer> NativeSocket::Recv(std::span<std::byte> buffer) {
    if (buffer.empty()) {
        return IoTransfer{};
    }
    const int rec = recv(static_cast<SOCKET>(handle_), reinterpret_cast<char*>(buffer.data()),
                         static_cast<int>(buffer.size()), 0);
    if (rec == 0) {
        return IoTransfer{.bytes = 0, .would_block = false, .closed = true};
    }
    if (rec == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (IsWouldBlock(err)) {
            return IoTransfer{.bytes = 0, .would_block = true, .closed = false};
        }
        return MakeError(ErrorCode::NetworkError, std::format("recv failed (WSA {})", err));
    }
    return IoTransfer{
        .bytes = static_cast<std::size_t>(rec), .would_block = false, .closed = false};
}

Result<std::size_t> NativeSocket::SendTo(std::span<const std::byte> data,
                                         const Endpoint& destination) {
    sockaddr_storage ss{};
    const int len = FillSockAddr(destination, ss);
    const int sent =
        sendto(static_cast<SOCKET>(handle_), reinterpret_cast<const char*>(data.data()),
               static_cast<int>(data.size()), 0, reinterpret_cast<const sockaddr*>(&ss), len);
    if (sent == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (IsWouldBlock(err)) {
            return std::size_t{0};
        }
        return MakeError(ErrorCode::NetworkError, std::format("sendto failed (WSA {})", err));
    }
    return static_cast<std::size_t>(sent);
}

Result<std::optional<std::pair<std::size_t, Endpoint>>>
NativeSocket::RecvFrom(std::span<std::byte> buffer) {
    sockaddr_storage ss{};
    int len = sizeof(ss);
    const int rec =
        recvfrom(static_cast<SOCKET>(handle_), reinterpret_cast<char*>(buffer.data()),
                 static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&ss), &len);
    if (rec == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (IsWouldBlock(err)) {
            return std::optional<std::pair<std::size_t, Endpoint>>{std::nullopt};
        }
        return MakeError(ErrorCode::NetworkError, std::format("recvfrom failed (WSA {})", err));
    }
    const auto ep = FromSockAddr(ss);
    if (!ep) {
        return MakeError(ErrorCode::NetworkError, "recvfrom returned unsupported address family");
    }
    return std::optional<std::pair<std::size_t, Endpoint>>{
        std::pair<std::size_t, Endpoint>{static_cast<std::size_t>(rec), *ep}};
}

Result<Endpoint> NativeSocket::LocalEndpoint() const {
    sockaddr_storage ss{};
    int len = sizeof(ss);
    if (getsockname(static_cast<SOCKET>(handle_), reinterpret_cast<sockaddr*>(&ss), &len) ==
        SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("getsockname failed (WSA {})", WSAGetLastError()));
    }
    const auto ep = FromSockAddr(ss);
    if (!ep) {
        return MakeError(ErrorCode::NetworkError, "Unsupported socket family");
    }
    return *ep;
}

Result<int> NativeSocket::GetSocketError() const {
    int err_val = 0;
    int opt_len = sizeof(err_val);
    if (getsockopt(static_cast<SOCKET>(handle_), SOL_SOCKET, SO_ERROR,
                   reinterpret_cast<char*>(&err_val), &opt_len) == SOCKET_ERROR) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("getsockopt(SO_ERROR) failed (WSA {})", WSAGetLastError()));
    }
    return err_val;
}

} // namespace harbour
