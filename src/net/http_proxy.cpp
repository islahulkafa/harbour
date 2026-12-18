#include "net/http_proxy.hpp"

#include <array>
#include <charconv>
#include <cstring>
#include <format>

#include "platform/endpoint.hpp"
#include "platform/poller.hpp"

namespace harbour {

namespace {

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
                return MakeError(ErrorCode::Timeout, "HTTP proxy send timeout");
            }
            (void)poller.Update(sock.NativeHandle(), PollEvents::Write);
            auto ev = poller.Poll(rem);
            if (!ev || ev->empty()) {
                return MakeError(ErrorCode::Timeout, "HTTP proxy send poll timeout");
            }
        }
    }
    return {};
}

[[nodiscard]] Result<void> RecvIntoBlocking(NativeSocket& sock, Poller& poller,
                                            std::vector<std::byte>& rx,
                                            std::chrono::steady_clock::time_point deadline) {
    const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (rem.count() <= 0) {
        return MakeError(ErrorCode::Timeout, "HTTP proxy recv timeout");
    }
    (void)poller.Update(sock.NativeHandle(), PollEvents::Read);
    auto ev = poller.Poll(rem);
    if (!ev || ev->empty()) {
        return MakeError(ErrorCode::Timeout, "HTTP proxy recv poll timeout");
    }
    std::array<std::byte, 1024> tmp{};
    auto rec = sock.Recv(tmp);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->bytes > 0) {
        rx.insert(rx.end(), tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(rec->bytes));
    }
    if (rec->closed && rec->bytes == 0U) {
        return MakeError(ErrorCode::NetworkError, "HTTP proxy closed connection unexpectedly");
    }
    return {};
}

} // namespace

std::string Base64Encode(std::span<const std::byte> data) {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2U) / 3U) * 4U);
    for (std::size_t i = 0; i < data.size(); i += 3U) {
        const std::uint32_t b0 = static_cast<std::uint8_t>(data[i]);
        const std::uint32_t b1 =
            (i + 1U < data.size()) ? static_cast<std::uint8_t>(data[i + 1U]) : 0U;
        const std::uint32_t b2 =
            (i + 2U < data.size()) ? static_cast<std::uint8_t>(data[i + 2U]) : 0U;
        const std::uint32_t triple = (b0 << 16U) | (b1 << 8U) | b2;
        out.push_back(kAlphabet[(triple >> 18U) & 0x3FU]);
        out.push_back(kAlphabet[(triple >> 12U) & 0x3FU]);
        out.push_back((i + 1U < data.size()) ? kAlphabet[(triple >> 6U) & 0x3FU] : '=');
        out.push_back((i + 2U < data.size()) ? kAlphabet[triple & 0x3FU] : '=');
    }
    return out;
}

Result<std::vector<std::byte>> EncodeHttpConnectRequest(std::string_view target_host,
                                                        std::uint16_t target_port,
                                                        std::string_view username,
                                                        std::string_view password) {
    if (target_host.empty() || target_port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "HTTP CONNECT target host/port invalid");
    }
    if (target_host.find('\r') != std::string_view::npos ||
        target_host.find('\n') != std::string_view::npos ||
        username.find('\r') != std::string_view::npos ||
        username.find('\n') != std::string_view::npos ||
        password.find('\r') != std::string_view::npos ||
        password.find('\n') != std::string_view::npos) {
        return MakeError(ErrorCode::InvalidArgument, "HTTP CONNECT header contains CR/LF");
    }

    const bool is_ipv6_literal =
        target_host.find(':') != std::string_view::npos && target_host.front() != '[';
    const std::string authority = is_ipv6_literal ? std::format("[{}]:{}", target_host, target_port)
                                                  : std::format("{}:{}", target_host, target_port);

    std::string req = std::format("CONNECT {} HTTP/1.1\r\nHost: {}\r\n", authority, authority);
    if (!username.empty() || !password.empty()) {
        const std::string creds = std::format("{}:{}", username, password);
        const std::string encoded =
            Base64Encode(std::as_bytes(std::span<const char>(creds.data(), creds.size())));
        req += std::format("Proxy-Authorization: Basic {}\r\n", encoded);
    }
    req += "\r\n";

    std::vector<std::byte> out(req.size());
    std::memcpy(out.data(), req.data(), req.size());
    return out;
}

Result<std::optional<std::size_t>> ParseHttpConnectResponse(std::span<const std::byte> data) {
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    const std::size_t header_end = text.find("\r\n\r\n");
    if (header_end == std::string_view::npos) {
        if (text.size() > 16384U) {
            return MakeError(ErrorCode::ProtocolError, "HTTP CONNECT response headers too large");
        }
        return std::optional<std::size_t>{std::nullopt};
    }

    const std::size_t line_end = text.find("\r\n");
    const std::string_view status_line = text.substr(0, line_end);
    if (!status_line.starts_with("HTTP/1.")) {
        return MakeError(ErrorCode::ProtocolError, "Invalid HTTP CONNECT status line");
    }
    const std::size_t sp1 = status_line.find(' ');
    if (sp1 == std::string_view::npos) {
        return MakeError(ErrorCode::ProtocolError, "Malformed HTTP CONNECT status line");
    }
    std::size_t code_start = sp1 + 1U;
    while (code_start < status_line.size() && status_line[code_start] == ' ') {
        ++code_start;
    }
    int status_code = 0;
    const auto [ptr, ec] = std::from_chars(status_line.data() + code_start,
                                           status_line.data() + status_line.size(), status_code);
    if (ec != std::errc{} || ptr == status_line.data() + code_start) {
        return MakeError(ErrorCode::ProtocolError, "Invalid HTTP CONNECT status code");
    }
    if (status_code == 407) {
        return MakeError(ErrorCode::PermissionDenied, "HTTP proxy authentication required (407)");
    }
    if (status_code < 200 || status_code >= 300) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("HTTP CONNECT failed with status {}", status_code));
    }

    return std::optional<std::size_t>{header_end + 4U};
}

Result<NativeSocket> HttpProxyConnectBlocking(const ProxySettings& proxy,
                                              std::string_view target_host,
                                              std::uint16_t target_port,
                                              std::chrono::milliseconds timeout) {
    if (!proxy.enabled || proxy.host.empty() || proxy.port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "HTTP proxy configuration invalid");
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto proxy_eps = ResolveHost(proxy.host, proxy.port);
    if (!proxy_eps || proxy_eps->empty()) {
        return MakeError(ErrorCode::NetworkError, "Failed to resolve HTTP proxy host");
    }

    std::optional<NativeSocket> sock;
    for (const auto& ep : *proxy_eps) {
        auto s = NativeSocket::CreateTcp(ep.ip.IsV6());
        if (!s) {
            continue;
        }
        (void)s->SetNonBlocking(true);
        auto c = s->Connect(ep);
        if (!c) {
            continue;
        }
        if (*c) {
            sock = std::move(*s);
            break;
        }
        auto poller = Poller::Create();
        if (!poller || !poller->Add(s->NativeHandle(), PollEvents::Write)) {
            continue;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (rem.count() <= 0) {
            return MakeError(ErrorCode::Timeout, "HTTP proxy TCP connect timeout");
        }
        auto ev = poller->Poll(rem);
        if (!ev || ev->empty()) {
            continue;
        }
        auto err = s->GetSocketError();
        if (err && *err == 0) {
            sock = std::move(*s);
            break;
        }
    }
    if (!sock) {
        return MakeError(ErrorCode::NetworkError, "Failed to connect to HTTP proxy");
    }

    auto poller = Poller::Create();
    if (!poller) {
        return std::unexpected(poller.error());
    }
    if (auto r = poller->Add(sock->NativeHandle(), PollEvents::Read | PollEvents::Write); !r) {
        return std::unexpected(r.error());
    }

    auto req = EncodeHttpConnectRequest(target_host, target_port, proxy.username, proxy.password);
    if (!req) {
        return std::unexpected(req.error());
    }
    if (auto sr = SendAllBlocking(*sock, *poller, *req, deadline); !sr) {
        return std::unexpected(sr.error());
    }

    std::vector<std::byte> rx;
    while (true) {
        auto parsed = ParseHttpConnectResponse(rx);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        if (parsed->has_value()) {
            break;
        }
        if (auto rr = RecvIntoBlocking(*sock, *poller, rx, deadline); !rr) {
            return std::unexpected(rr.error());
        }
    }

    return std::move(*sock);
}

} // namespace harbour
