#include "net/socks5.hpp"

#include <algorithm>
#include <array>

#include "core/rust_ffi.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"

namespace harbour {

namespace {

[[nodiscard]] HarbourIpAddr ToFfiIp(const IpAddress& ip) noexcept {
    HarbourIpAddr out{.is_v6 = ip.IsV6(), .bytes = {}};
    if (out.is_v6) {
        std::ranges::copy(ip.AsV6(), out.bytes);
    } else {
        std::ranges::copy(ip.AsV4(), out.bytes);
    }
    return out;
}

[[nodiscard]] Result<Endpoint> DecodeSocks5Endpoint(const HarbourSocks5Packet& packet,
                                                      std::span<const std::byte> data) {
    if (packet.domain_offset != 0U) {
        const auto name = data.subspan(packet.domain_offset, packet.domain_len);
        const std::string_view host(reinterpret_cast<const char*>(name.data()), name.size());
        if (auto parsed = IpAddress::Parse(host)) {
            return Endpoint{*parsed, packet.endpoint.port};
        }
        auto resolved = ResolveHost(host, 0);
        if (!resolved || resolved->empty()) {
            return MakeError(ErrorCode::NetworkError, "Failed to resolve SOCKS5 domain address");
        }
        return Endpoint{resolved->front().ip, packet.endpoint.port};
    }
    const auto& ip = packet.endpoint.ip;
    if (ip.is_v6) {
        IpAddress::V6Bytes bytes{};
        std::ranges::copy(ip.bytes, bytes.begin());
        return Endpoint{IpAddress(bytes), packet.endpoint.port};
    }
    IpAddress::V4Bytes bytes{};
    std::copy_n(ip.bytes, bytes.size(), bytes.begin());
    return Endpoint{IpAddress(bytes), packet.endpoint.port};
}

[[nodiscard]] Result<void> SendAllBlocking(NativeSocket& sock, Poller& poller,
                                           std::span<const std::byte> data,
                                           std::chrono::steady_clock::time_point deadline) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        auto res = sock.Send(data.subspan(sent));
        if (!res) {
            return std::unexpected(res.error());
        }
        sent += res->bytes;
        if (sent >= data.size()) {
            break;
        }
        if (res->would_block || res->bytes == 0U) {
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (rem.count() <= 0) {
                return MakeError(ErrorCode::Timeout, "SOCKS5 send timeout");
            }
            (void)poller.Update(sock.NativeHandle(), PollEvents::Write);
            auto ev = poller.Poll(rem);
            if (!ev || ev->empty()) {
                return MakeError(ErrorCode::Timeout, "SOCKS5 send poll timeout");
            }
        }
    }
    return {};
}

[[nodiscard]] Result<void> RecvIntoBlocking(NativeSocket& sock, Poller& poller,
                                            std::vector<std::byte>& buf,
                                            std::chrono::steady_clock::time_point deadline) {
    std::array<std::byte, 512> chunk{};
    auto rec = sock.Recv(chunk);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->bytes > 0) {
        buf.insert(buf.end(), chunk.begin(),
                   chunk.begin() + static_cast<std::ptrdiff_t>(rec->bytes));
        return {};
    }
    if (rec->closed) {
        return MakeError(ErrorCode::NetworkError, "SOCKS5 proxy closed connection");
    }
    const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (rem.count() <= 0) {
        return MakeError(ErrorCode::Timeout, "SOCKS5 recv timeout");
    }
    (void)poller.Update(sock.NativeHandle(), PollEvents::Read);
    auto ev = poller.Poll(rem);
    if (!ev || ev->empty()) {
        return MakeError(ErrorCode::Timeout, "SOCKS5 recv poll timeout");
    }
    auto rec2 = sock.Recv(chunk);
    if (!rec2) {
        return std::unexpected(rec2.error());
    }
    if (rec2->closed && rec2->bytes == 0U) {
        return MakeError(ErrorCode::NetworkError, "SOCKS5 proxy closed connection");
    }
    if (rec2->bytes > 0) {
        buf.insert(buf.end(), chunk.begin(),
                   chunk.begin() + static_cast<std::ptrdiff_t>(rec2->bytes));
    }
    return {};
}

} // namespace

std::vector<std::byte> EncodeSocks5Greeting(bool allow_user_pass) {
    ffi::ScopedFfiBytes out;
    if (harbour_rs_socks5_greeting_encode(allow_user_pass, &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<std::optional<std::uint8_t>> ParseSocks5MethodSelection(std::span<const std::byte> data,
                                                               std::size_t& consumed) {
    consumed = 0U;
    std::uint8_t method{};
    ffi::ScopedFfiBytes error;
    const auto status =
        harbour_rs_socks5_method_parse(ffi::FfiByteView(data), &method, &consumed, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return consumed == 0U ? std::optional<std::uint8_t>{} : std::optional{method};
}

Result<std::vector<std::byte>> EncodeSocks5UserPassAuth(std::string_view username,
                                                        std::string_view password) {
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_socks5_auth_encode(
        ffi::FfiByteView(username), ffi::FfiByteView(password), &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out.ToVector();
}

Result<bool> ParseSocks5UserPassReply(std::span<const std::byte> data, std::size_t& consumed) {
    consumed = 0U;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_socks5_auth_parse(ffi::FfiByteView(data), &consumed, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return consumed != 0U;
}

Result<std::vector<std::byte>> EncodeSocks5ConnectRequest(std::string_view target_host,
                                                          std::uint16_t target_port,
                                                          bool force_domain) {
    std::optional<HarbourIpAddr> ip;
    if (!force_domain && !target_host.empty() && target_port != 0U) {
        if (const auto parsed = IpAddress::Parse(target_host); parsed) {
            ip = ToFfiIp(*parsed);
        }
    }
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_socks5_connect_encode(
        ffi::FfiByteView(target_host), target_port, ip ? &*ip : nullptr, &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out.ToVector();
}

Result<bool> ParseSocks5ConnectReply(std::span<const std::byte> data, std::size_t& consumed) {
    consumed = 0U;
    ffi::ScopedFfiBytes error;
    const auto status =
        harbour_rs_socks5_connect_parse(ffi::FfiByteView(data), &consumed, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return consumed != 0U;
}

namespace {

struct Socks5ControlSession {
    NativeSocket sock;
    Endpoint proxy_ep;
    Poller poller;
    std::vector<std::byte> rx;
};

[[nodiscard]] Result<Socks5ControlSession>
OpenSocks5ControlSession(const ProxySettings& proxy,
                         std::chrono::steady_clock::time_point deadline) {
    if (!proxy.enabled || proxy.host.empty() || proxy.port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 proxy is not configured");
    }

    auto endpoints = ResolveHost(proxy.host, proxy.port);
    if (!endpoints || endpoints->empty()) {
        return MakeError(ErrorCode::NetworkError, "Failed to resolve SOCKS5 proxy host");
    }

    std::optional<NativeSocket> sock;
    Endpoint proxy_ep{};
    for (const auto& ep : *endpoints) {
        auto s = NativeSocket::CreateTcp(ep.ip.IsV6());
        if (!s || !s->SetNonBlocking(true)) {
            continue;
        }
        auto conn = s->Connect(ep);
        if (!conn) {
            continue;
        }
        if (*conn) {
            sock = std::move(*s);
            proxy_ep = ep;
            break;
        }
        auto poller = Poller::Create();
        if (!poller || !poller->Add(s->NativeHandle(), PollEvents::Write)) {
            continue;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (rem.count() <= 0) {
            break;
        }
        auto ready = poller->Poll(rem);
        if (ready && !ready->empty()) {
            auto err = s->GetSocketError();
            if (err && *err == 0 && !HasEvent((*ready)[0].events, PollEvents::Error)) {
                sock = std::move(*s);
                proxy_ep = ep;
                break;
            }
        }
    }

    if (!sock) {
        return MakeError(ErrorCode::NetworkError, "Failed to connect to SOCKS5 proxy");
    }

    auto poller = Poller::Create();
    if (!poller) {
        return std::unexpected(poller.error());
    }
    if (auto r = poller->Add(sock->NativeHandle(), PollEvents::Read | PollEvents::Write); !r) {
        return std::unexpected(r.error());
    }

    const bool has_creds = !proxy.username.empty() || !proxy.password.empty();
    const auto greeting = EncodeSocks5Greeting(has_creds);
    if (auto sr = SendAllBlocking(*sock, *poller, greeting, deadline); !sr) {
        return std::unexpected(sr.error());
    }

    std::vector<std::byte> rx;
    std::uint8_t selected_method = 0xFFU;
    while (true) {
        std::size_t consumed = 0;
        auto sel = ParseSocks5MethodSelection(rx, consumed);
        if (!sel) {
            return std::unexpected(sel.error());
        }
        if (sel->has_value()) {
            selected_method = **sel;
            rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(consumed));
            break;
        }
        if (auto rr = RecvIntoBlocking(*sock, *poller, rx, deadline); !rr) {
            return std::unexpected(rr.error());
        }
    }

    if (selected_method == 0x02U) {
        if (!has_creds) {
            return MakeError(ErrorCode::PermissionDenied, "SOCKS5 proxy requires credentials");
        }
        auto auth = EncodeSocks5UserPassAuth(proxy.username, proxy.password);
        if (!auth) {
            return std::unexpected(auth.error());
        }
        if (auto sr = SendAllBlocking(*sock, *poller, *auth, deadline); !sr) {
            return std::unexpected(sr.error());
        }
        while (true) {
            std::size_t consumed = 0;
            auto ar = ParseSocks5UserPassReply(rx, consumed);
            if (!ar) {
                return std::unexpected(ar.error());
            }
            if (*ar) {
                rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(consumed));
                break;
            }
            if (auto rr = RecvIntoBlocking(*sock, *poller, rx, deadline); !rr) {
                return std::unexpected(rr.error());
            }
        }
    } else if (selected_method != 0x00U) {
        return MakeError(ErrorCode::ProtocolError, "SOCKS5 proxy selected unsupported auth method");
    }

    return Socks5ControlSession{
        .sock = std::move(*sock),
        .proxy_ep = proxy_ep,
        .poller = std::move(*poller),
        .rx = std::move(rx),
    };
}

} // namespace

Result<NativeSocket> Socks5ConnectBlocking(const ProxySettings& proxy, std::string_view target_host,
                                           std::uint16_t target_port,
                                           std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto session = OpenSocks5ControlSession(proxy, deadline);
    if (!session) {
        return std::unexpected(session.error());
    }

    auto conn_req = EncodeSocks5ConnectRequest(target_host, target_port, true);
    if (!conn_req) {
        return std::unexpected(conn_req.error());
    }
    if (auto sr = SendAllBlocking(session->sock, session->poller, *conn_req, deadline); !sr) {
        return std::unexpected(sr.error());
    }

    while (true) {
        std::size_t consumed = 0;
        auto cr = ParseSocks5ConnectReply(session->rx, consumed);
        if (!cr) {
            return std::unexpected(cr.error());
        }
        if (*cr) {
            break;
        }
        if (auto rr = RecvIntoBlocking(session->sock, session->poller, session->rx, deadline);
            !rr) {
            return std::unexpected(rr.error());
        }
    }

    return std::move(session->sock);
}

Result<std::vector<std::byte>> EncodeSocks5UdpAssociateRequest(std::string_view client_host,
                                                               std::uint16_t client_port) {
    std::optional<HarbourIpAddr> ip;
    if (!client_host.empty()) {
        if (const auto parsed = IpAddress::Parse(client_host); parsed) {
            ip = ToFfiIp(*parsed);
        }
    }
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_socks5_udp_associate_encode(
        ffi::FfiByteView(client_host), client_port, ip ? &*ip : nullptr, &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out.ToVector();
}

Result<std::optional<Endpoint>> ParseSocks5UdpAssociateReply(std::span<const std::byte> data,
                                                             std::size_t& consumed) {
    consumed = 0U;
    HarbourSocks5Packet packet{};
    ffi::ScopedFfiBytes error;
    const auto status =
        harbour_rs_socks5_udp_associate_parse(ffi::FfiByteView(data), &packet, &error.raw);
    if (packet.consumed == 0U) {
        if (status != HARBOUR_FFI_OK) {
            return ffi::MakeFfiError(status, error);
        }
        return std::optional<Endpoint>{};
    }
    // The legacy parser resolves the relay before reporting a proxy rejection.
    auto endpoint = DecodeSocks5Endpoint(packet, data);
    if (!endpoint) {
        return std::unexpected(endpoint.error());
    }
    consumed = packet.consumed;
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return std::optional{*endpoint};
}

Result<std::vector<std::byte>> EncodeSocks5UdpDatagram(const Endpoint& target,
                                                       std::span<const std::byte> payload) {
    const HarbourEndpoint endpoint{ToFfiIp(target.ip), target.port};
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_socks5_udp_datagram_encode(&endpoint, ffi::FfiByteView(payload),
                                                             &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out.ToVector();
}

Result<std::pair<Endpoint, std::span<const std::byte>>>
ParseSocks5UdpDatagram(std::span<const std::byte> datagram) {
    HarbourSocks5Packet packet{};
    ffi::ScopedFfiBytes error;
    const auto status =
        harbour_rs_socks5_udp_datagram_parse(ffi::FfiByteView(datagram), &packet, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    auto endpoint = DecodeSocks5Endpoint(packet, datagram);
    if (!endpoint) {
        return std::unexpected(endpoint.error());
    }
    return std::pair{*endpoint, datagram.subspan(packet.consumed)};
}

Result<Socks5UdpAssociation> Socks5UdpAssociateBlocking(const ProxySettings& proxy,
                                                        std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto session = OpenSocks5ControlSession(proxy, deadline);
    if (!session) {
        return std::unexpected(session.error());
    }

    const std::string_view bind_hint = session->proxy_ep.ip.IsV6() ? "::" : "0.0.0.0";
    auto req = EncodeSocks5UdpAssociateRequest(bind_hint, 0);
    if (!req) {
        return std::unexpected(req.error());
    }
    if (auto sr = SendAllBlocking(session->sock, session->poller, *req, deadline); !sr) {
        return std::unexpected(sr.error());
    }

    Endpoint relay{};
    while (true) {
        std::size_t consumed = 0;
        auto rep = ParseSocks5UdpAssociateReply(session->rx, consumed);
        if (!rep) {
            return std::unexpected(rep.error());
        }
        if (rep->has_value()) {
            relay = **rep;
            break;
        }
        if (auto rr = RecvIntoBlocking(session->sock, session->poller, session->rx, deadline);
            !rr) {
            return std::unexpected(rr.error());
        }
    }

    if (relay.port == 0U) {
        return MakeError(ErrorCode::ProtocolError, "SOCKS5 UDP associate returned port 0");
    }
    if (relay.ip == IpAddress::AnyV4() || relay.ip == IpAddress::AnyV6()) {
        relay.ip = session->proxy_ep.ip;
    }

    return Socks5UdpAssociation{
        .control_socket = std::move(session->sock),
        .relay_endpoint = relay,
    };
}

} // namespace harbour
