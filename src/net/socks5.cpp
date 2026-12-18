#include "net/socks5.hpp"

#include <array>
#include <cstring>
#include <format>
#include <memory>

#include "platform/endpoint.hpp"
#include "platform/poller.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string_view Socks5ReplyMessage(std::uint8_t rep) noexcept {
    switch (rep) {
    case 0x01:
        return "General SOCKS server failure";
    case 0x02:
        return "Connection not allowed by ruleset";
    case 0x03:
        return "Network unreachable";
    case 0x04:
        return "Host unreachable";
    case 0x05:
        return "Connection refused";
    case 0x06:
        return "TTL expired";
    case 0x07:
        return "Command not supported";
    case 0x08:
        return "Address type not supported";
    default:
        return "Unknown SOCKS5 error";
    }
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
    if (allow_user_pass) {
        return {std::byte{0x05}, std::byte{0x02}, std::byte{0x00}, std::byte{0x02}};
    }
    return {std::byte{0x05}, std::byte{0x01}, std::byte{0x00}};
}

Result<std::optional<std::uint8_t>> ParseSocks5MethodSelection(std::span<const std::byte> data,
                                                               std::size_t& consumed) {
    consumed = 0;
    if (data.size() < 2U) {
        return std::optional<std::uint8_t>{std::nullopt};
    }
    if (std::to_integer<std::uint8_t>(data[0]) != 0x05U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid SOCKS5 version in greeting reply");
    }
    const auto method = std::to_integer<std::uint8_t>(data[1]);
    if (method == 0xFFU) {
        return MakeError(ErrorCode::PermissionDenied, "SOCKS5 proxy rejected all auth methods");
    }
    consumed = 2U;
    return std::optional<std::uint8_t>{method};
}

Result<std::vector<std::byte>> EncodeSocks5UserPassAuth(std::string_view username,
                                                        std::string_view password) {
    if (username.size() > 255U || password.size() > 255U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 credentials exceed 255 bytes");
    }
    std::vector<std::byte> out;
    out.reserve(3U + username.size() + password.size());
    out.push_back(std::byte{0x01});
    out.push_back(static_cast<std::byte>(username.size()));
    for (char c : username) {
        out.push_back(static_cast<std::byte>(c));
    }
    out.push_back(static_cast<std::byte>(password.size()));
    for (char c : password) {
        out.push_back(static_cast<std::byte>(c));
    }
    return out;
}

Result<bool> ParseSocks5UserPassReply(std::span<const std::byte> data, std::size_t& consumed) {
    consumed = 0;
    if (data.size() < 2U) {
        return false;
    }
    if (std::to_integer<std::uint8_t>(data[0]) != 0x01U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid SOCKS5 auth reply version");
    }
    if (std::to_integer<std::uint8_t>(data[1]) != 0x00U) {
        return MakeError(ErrorCode::PermissionDenied,
                         "SOCKS5 username/password authentication failed");
    }
    consumed = 2U;
    return true;
}

Result<std::vector<std::byte>> EncodeSocks5ConnectRequest(std::string_view target_host,
                                                          std::uint16_t target_port,
                                                          bool force_domain) {
    if (target_host.empty() || target_port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid SOCKS5 target host or port");
    }

    std::vector<std::byte> out;
    out.push_back(std::byte{0x05});
    out.push_back(std::byte{0x01});
    out.push_back(std::byte{0x00});

    if (!force_domain) {
        if (auto ip = IpAddress::Parse(target_host); ip.has_value()) {
            if (ip->IsV4()) {
                out.push_back(std::byte{0x01});
                const auto& b = ip->AsV4();
                for (std::uint8_t octet : b) {
                    out.push_back(static_cast<std::byte>(octet));
                }
            } else {
                out.push_back(std::byte{0x04});
                const auto& b = ip->AsV6();
                for (std::uint8_t octet : b) {
                    out.push_back(static_cast<std::byte>(octet));
                }
            }
            out.push_back(static_cast<std::byte>((target_port >> 8U) & 0xFFU));
            out.push_back(static_cast<std::byte>(target_port & 0xFFU));
            return out;
        }
    }

    if (target_host.size() > 255U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 target hostname exceeds 255 bytes");
    }
    out.push_back(std::byte{0x03});
    out.push_back(static_cast<std::byte>(target_host.size()));
    for (char c : target_host) {
        out.push_back(static_cast<std::byte>(c));
    }
    out.push_back(static_cast<std::byte>((target_port >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(target_port & 0xFFU));
    return out;
}

Result<bool> ParseSocks5ConnectReply(std::span<const std::byte> data, std::size_t& consumed) {
    consumed = 0;
    if (data.size() < 4U) {
        return false;
    }
    if (std::to_integer<std::uint8_t>(data[0]) != 0x05U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid SOCKS5 version in connect reply");
    }
    const auto rep = std::to_integer<std::uint8_t>(data[1]);
    const auto atyp = std::to_integer<std::uint8_t>(data[3]);

    std::size_t total_len = 0;
    if (atyp == 0x01U) {
        total_len = 10U;
    } else if (atyp == 0x04U) {
        total_len = 22U;
    } else if (atyp == 0x03U) {
        if (data.size() < 5U) {
            return false;
        }
        const auto dlen = std::to_integer<std::uint8_t>(data[4]);
        total_len = 4U + 1U + static_cast<std::size_t>(dlen) + 2U;
    } else {
        return MakeError(ErrorCode::ProtocolError, "Unsupported SOCKS5 reply ATYP");
    }

    if (data.size() < total_len) {
        return false;
    }
    consumed = total_len;
    if (rep != 0x00U) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("SOCKS5 connect failed: {}", Socks5ReplyMessage(rep)));
    }
    return true;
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

void AppendSocks5Address(std::vector<std::byte>& out, const Endpoint& ep) {
    if (ep.ip.IsV4()) {
        out.push_back(std::byte{0x01});
        for (std::uint8_t octet : ep.ip.AsV4()) {
            out.push_back(static_cast<std::byte>(octet));
        }
    } else {
        out.push_back(std::byte{0x04});
        for (std::uint8_t octet : ep.ip.AsV6()) {
            out.push_back(static_cast<std::byte>(octet));
        }
    }
    out.push_back(static_cast<std::byte>((ep.port >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(ep.port & 0xFFU));
}

[[nodiscard]] Result<std::optional<std::pair<Endpoint, std::size_t>>>
ParseSocks5AddressAndPort(std::span<const std::byte> data, std::size_t offset) {
    if (data.size() <= offset) {
        return std::optional<std::pair<Endpoint, std::size_t>>{std::nullopt};
    }
    const auto atyp = std::to_integer<std::uint8_t>(data[offset]);
    std::size_t addr_len = 0U;
    std::size_t addr_start = offset + 1U;
    if (atyp == 0x01U) {
        addr_len = 4U;
    } else if (atyp == 0x04U) {
        addr_len = 16U;
    } else if (atyp == 0x03U) {
        if (data.size() < offset + 2U) {
            return std::optional<std::pair<Endpoint, std::size_t>>{std::nullopt};
        }
        addr_len = std::to_integer<std::uint8_t>(data[offset + 1U]);
        addr_start = offset + 2U;
    } else {
        return MakeError(ErrorCode::ProtocolError, "Unsupported SOCKS5 address type");
    }

    const std::size_t total_end = addr_start + addr_len + 2U;
    if (data.size() < total_end) {
        return std::optional<std::pair<Endpoint, std::size_t>>{std::nullopt};
    }

    IpAddress ip{};
    if (atyp == 0x01U) {
        std::array<std::uint8_t, 4> bytes{};
        for (std::size_t i = 0; i < 4U; ++i) {
            bytes[i] = std::to_integer<std::uint8_t>(data[addr_start + i]);
        }
        ip = IpAddress(bytes);
    } else if (atyp == 0x04U) {
        std::array<std::uint8_t, 16> bytes{};
        for (std::size_t i = 0; i < 16U; ++i) {
            bytes[i] = std::to_integer<std::uint8_t>(data[addr_start + i]);
        }
        ip = IpAddress(bytes);
    } else {
        const std::string_view host(reinterpret_cast<const char*>(data.data() + addr_start),
                                    addr_len);
        if (auto parsed = IpAddress::Parse(host)) {
            ip = *parsed;
        } else {
            auto resolved = ResolveHost(host, 0);
            if (!resolved || resolved->empty()) {
                return MakeError(ErrorCode::NetworkError,
                                 "Failed to resolve SOCKS5 domain address");
            }
            ip = (*resolved)[0].ip;
        }
    }

    const auto port_hi = std::to_integer<std::uint16_t>(data[addr_start + addr_len]);
    const auto port_lo = std::to_integer<std::uint16_t>(data[addr_start + addr_len + 1U]);
    const auto port = static_cast<std::uint16_t>((port_hi << 8U) | port_lo);
    return std::optional<std::pair<Endpoint, std::size_t>>{
        std::pair<Endpoint, std::size_t>{Endpoint{ip, port}, total_end}};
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
    if (client_host.empty()) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 UDP associate client host is empty");
    }
    std::vector<std::byte> out;
    out.push_back(std::byte{0x05});
    out.push_back(std::byte{0x03});
    out.push_back(std::byte{0x00});
    if (auto ip = IpAddress::Parse(client_host)) {
        AppendSocks5Address(out, Endpoint{*ip, client_port});
        return out;
    }
    if (client_host.size() > 255U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 UDP associate host exceeds 255 bytes");
    }
    out.push_back(std::byte{0x03});
    out.push_back(static_cast<std::byte>(client_host.size()));
    for (char c : client_host) {
        out.push_back(static_cast<std::byte>(c));
    }
    out.push_back(static_cast<std::byte>((client_port >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(client_port & 0xFFU));
    return out;
}

Result<std::optional<Endpoint>> ParseSocks5UdpAssociateReply(std::span<const std::byte> data,
                                                             std::size_t& consumed) {
    consumed = 0;
    if (data.size() < 4U) {
        return std::optional<Endpoint>{std::nullopt};
    }
    if (std::to_integer<std::uint8_t>(data[0]) != 0x05U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid SOCKS5 version in UDP associate reply");
    }
    const auto rep = std::to_integer<std::uint8_t>(data[1]);
    auto parsed = ParseSocks5AddressAndPort(data, 3U);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (!parsed->has_value()) {
        return std::optional<Endpoint>{std::nullopt};
    }
    consumed = (*parsed)->second;
    if (rep != 0x00U) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("SOCKS5 UDP associate failed: {}", Socks5ReplyMessage(rep)));
    }
    return std::optional<Endpoint>{(*parsed)->first};
}

Result<std::vector<std::byte>> EncodeSocks5UdpDatagram(const Endpoint& target,
                                                       std::span<const std::byte> payload) {
    if (target.port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 UDP target port is 0");
    }
    std::vector<std::byte> out;
    out.reserve(24U + payload.size());
    out.push_back(std::byte{0x00});
    out.push_back(std::byte{0x00});
    out.push_back(std::byte{0x00});
    AppendSocks5Address(out, target);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

Result<std::pair<Endpoint, std::span<const std::byte>>>
ParseSocks5UdpDatagram(std::span<const std::byte> datagram) {
    if (datagram.size() < 4U) {
        return MakeError(ErrorCode::ProtocolError, "SOCKS5 UDP datagram truncated");
    }
    if (std::to_integer<std::uint8_t>(datagram[0]) != 0x00U ||
        std::to_integer<std::uint8_t>(datagram[1]) != 0x00U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid SOCKS5 UDP datagram RSV bytes");
    }
    if (std::to_integer<std::uint8_t>(datagram[2]) != 0x00U) {
        return MakeError(ErrorCode::ProtocolError, "Fragmented SOCKS5 UDP datagrams unsupported");
    }
    auto parsed = ParseSocks5AddressAndPort(datagram, 3U);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (!parsed->has_value()) {
        return MakeError(ErrorCode::ProtocolError, "SOCKS5 UDP datagram header truncated");
    }
    return std::pair<Endpoint, std::span<const std::byte>>{(*parsed)->first,
                                                           datagram.subspan((*parsed)->second)};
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
