#include "net/http_proxy.hpp"

#include <array>

#include "core/rust_ffi.hpp"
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
    ffi::ScopedFfiBytes out;
    if (harbour_rs_proxy_base64_encode(ffi::FfiByteView(data), &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToString();
}

Result<std::vector<std::byte>> EncodeHttpConnectRequest(std::string_view target_host,
                                                        std::uint16_t target_port,
                                                        std::string_view username,
                                                        std::string_view password) {
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_http_connect_encode(
        ffi::FfiByteView(target_host), target_port, ffi::FfiByteView(username),
        ffi::FfiByteView(password), &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out.ToVector();
}

Result<std::optional<std::size_t>> ParseHttpConnectResponse(std::span<const std::byte> data) {
    std::size_t consumed{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_http_connect_parse(ffi::FfiByteView(data), &consumed, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return consumed == 0U ? std::optional<std::size_t>{} : std::optional{consumed};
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
