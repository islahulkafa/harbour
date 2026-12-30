#include "tracker/http_client.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <format>
#include <variant>

#include "core/inflate.hpp"
#include "core/rust_ffi.hpp"
#include "core/version.hpp"
#include "net/http_proxy.hpp"
#include "net/socks5.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "platform/tls_stream.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

constexpr std::size_t kMaxHttpResponseBytes = 4ULL * 1024ULL * 1024ULL;

[[nodiscard]] std::string LowerTrim(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) {
        sv.remove_suffix(1U);
    }
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

[[nodiscard]] bool IsHeaderComplete(std::span<const std::byte> data,
                                    std::size_t& header_end) noexcept {
    const std::string_view sv(reinterpret_cast<const char*>(data.data()), data.size());
    const std::size_t idx = sv.find("\r\n\r\n");
    if (idx == std::string_view::npos) {
        return false;
    }
    header_end = idx + 4U;
    return true;
}

} // namespace

Result<HttpResponse> ParseHttpResponse(std::span<const std::byte> raw_bytes) {
    ffi::ScopedFfiHandle<HarbourHttpResponse, harbour_rs_free_http_response> out;
    ffi::ScopedFfiBytes error;
    const HarbourFfiByteView input{reinterpret_cast<const std::uint8_t*>(raw_bytes.data()),
                                   raw_bytes.size()};
    const auto status =
        harbour_rs_http_response_parse(input, kDefaultMaxInflateBytes, &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    HttpResponse response;
    response.status_code = out.raw.status_code;
    for (std::size_t i = 0; i < out.raw.headers_len; ++i) {
        const auto& header = out.raw.headers[i];
        response.headers.emplace(ffi::FfiBytesToString(header.key),
                                 ffi::FfiBytesToString(header.value));
    }
    response.body = ffi::FfiBytesToVector(out.raw.body);
    return response;
}

std::optional<std::uint32_t> ParseRetryAfterSeconds(std::string_view value) noexcept {
    const HarbourFfiByteView input{reinterpret_cast<const std::uint8_t*>(value.data()),
                                   value.size()};
    std::uint32_t seconds = 0;
    if (!harbour_rs_retry_after_seconds(input, &seconds)) {
        return std::nullopt;
    }
    return seconds;
}

Result<HttpResponse> HttpClient::Get(std::string_view url, std::chrono::milliseconds timeout,
                                     int max_redirects, const ProxySettings* proxy,
                                     const IpFilter* ip_filter, const BindConfig* bind_cfg,
                                     AddressFamilyFilter family_filter, bool omit_user_agent) {
    return Request("GET", url, {}, {}, timeout, max_redirects, proxy, ip_filter, bind_cfg,
                   family_filter, omit_user_agent);
}

Result<HttpResponse>
HttpClient::Request(std::string_view method, std::string_view url,
                    const std::vector<std::pair<std::string, std::string>>& extra_headers,
                    std::span<const std::byte> body, std::chrono::milliseconds timeout,
                    int max_redirects, const ProxySettings* proxy, const IpFilter* ip_filter,
                    const BindConfig* bind_cfg, AddressFamilyFilter family_filter,
                    bool omit_user_agent) {
    if (bind_cfg != nullptr && bind_cfg->IsBlocked()) {
        return MakeError(ErrorCode::NetworkError,
                         "Network traffic halted by interface kill-switch");
    }
    std::string current_url(url);
    for (int hop = 0; hop <= max_redirects; ++hop) {
        auto parsed = ParseUrl(current_url);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        if (parsed->scheme != "http" && parsed->scheme != "https") {
            return MakeError(ErrorCode::InvalidArgument, "HttpClient only supports http/https");
        }
        const bool use_tls = (parsed->scheme == "https");

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::optional<NativeSocket> connected_sock;
        if (proxy != nullptr && proxy->enabled) {
            if (ip_filter != nullptr) {
                if (auto ip = IpAddress::Parse(parsed->host); ip && ip_filter->IsBlocked(*ip)) {
                    return MakeError(ErrorCode::PermissionDenied,
                                     "Tracker IP blocked by IP filter");
                }
            }
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            const auto eff_timeout = rem.count() > 0 ? rem : std::chrono::milliseconds(1);
            auto proxied =
                (proxy->type == ProxyType::Http)
                    ? HttpProxyConnectBlocking(*proxy, parsed->host, parsed->port, eff_timeout)
                    : Socks5ConnectBlocking(*proxy, parsed->host, parsed->port, eff_timeout);
            if (!proxied) {
                return std::unexpected(proxied.error());
            }
            connected_sock = std::move(*proxied);
        } else {
            auto endpoints = ResolveHost(parsed->host, parsed->port);
            if (!endpoints || endpoints->empty()) {
                return MakeError(ErrorCode::NetworkError, "Failed to resolve HTTP host");
            }

            bool all_blocked = (ip_filter != nullptr);
            for (const auto& ep : *endpoints) {
                if (family_filter == AddressFamilyFilter::Ipv4Only && ep.ip.IsV6()) {
                    continue;
                }
                if (family_filter == AddressFamilyFilter::Ipv6Only && ep.ip.IsV4()) {
                    continue;
                }
                if (ip_filter != nullptr && ip_filter->IsBlocked(ep.ip)) {
                    continue;
                }
                all_blocked = false;
                std::optional<IpAddress> bind_ip;
                if (bind_cfg != nullptr && bind_cfg->restricted) {
                    bind_ip = bind_cfg->ForFamily(ep.ip.IsV6());
                    if (!bind_ip.has_value()) {
                        continue;
                    }
                }
                auto sock = NativeSocket::CreateTcp(ep.ip.IsV6());
                if (!sock)
                    continue;
                if (!sock->SetNonBlocking(true))
                    continue;
                if (bind_ip.has_value() && !sock->Bind(Endpoint{*bind_ip, 0})) {
                    continue;
                }
                auto conn = sock->Connect(ep);
                if (!conn)
                    continue;
                if (*conn) {
                    connected_sock = std::move(*sock);
                    break;
                }
                auto poller = Poller::Create();
                if (!poller || !poller->Add(sock->NativeHandle(), PollEvents::Write))
                    continue;

                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                if (rem.count() <= 0)
                    break;
                auto ready = poller->Poll(rem);
                if (ready && !ready->empty()) {
                    auto so_err = sock->GetSocketError();
                    if (so_err && *so_err == 0 &&
                        !HasEvent((*ready)[0].events, PollEvents::Error)) {
                        connected_sock = std::move(*sock);
                        break;
                    }
                }
            }
            if (!connected_sock && all_blocked) {
                return MakeError(ErrorCode::PermissionDenied, "Tracker IP blocked by IP filter");
            }
        }
        if (!connected_sock) {
            return MakeError(ErrorCode::NetworkError, "Failed to connect to HTTP host");
        }

        auto poller = Poller::Create();
        if (!poller) {
            return std::unexpected(poller.error());
        }

        std::variant<NativeSocket, TlsClientStream> transport = std::move(*connected_sock);
        NativeSocketHandle raw_handle = std::get<NativeSocket>(transport).NativeHandle();

        if (use_tls) {
            auto tls =
                TlsClientStream::Create(std::move(std::get<NativeSocket>(transport)), parsed->host);
            if (!tls) {
                return std::unexpected(tls.error());
            }
            transport = std::move(*tls);
            raw_handle = std::get<TlsClientStream>(transport).NativeHandle();
            if (auto r = poller->Add(raw_handle, PollEvents::Read | PollEvents::Write); !r) {
                return std::unexpected(r.error());
            }

            auto& tls_ref = std::get<TlsClientStream>(transport);
            while (!tls_ref.IsEstablished()) {
                const auto step = tls_ref.StepHandshake();
                if (!step) {
                    return std::unexpected(step.error());
                }
                if (*step == TlsStepStatus::Established) {
                    break;
                }
                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                if (rem.count() <= 0) {
                    return MakeError(ErrorCode::Timeout, "TLS handshake timeout");
                }
                const PollEvents interest =
                    (*step == TlsStepStatus::WantWrite) ? PollEvents::Write : PollEvents::Read;
                (void)poller->Update(raw_handle, interest);
                auto ev = poller->Poll(rem);
                if (!ev || ev->empty()) {
                    return MakeError(ErrorCode::Timeout, "TLS handshake poll timeout");
                }
            }
        } else {
            if (auto r = poller->Add(raw_handle, PollEvents::Read | PollEvents::Write); !r) {
                return std::unexpected(r.error());
            }
        }

        const std::string host_base = parsed->host.find(':') != std::string::npos
                                          ? std::format("[{}]", parsed->host)
                                          : parsed->host;
        const bool is_default_port =
            (use_tls && parsed->port == 443U) || (!use_tls && parsed->port == 80U);
        const std::string host_header =
            is_default_port ? host_base : std::format("{}:{}", host_base, parsed->port);
        bool has_accept_encoding = false;
        for (const auto& [k, _] : extra_headers) {
            if (LowerTrim(k) == "accept-encoding") {
                has_accept_encoding = true;
                break;
            }
        }
        std::string req_str = std::format("{} {} HTTP/1.1\r\n"
                                          "Host: {}\r\n",
                                          method, parsed->path_and_query, host_header);
        if (!omit_user_agent) {
            req_str += std::format("User-Agent: Harbour/{}\r\n", CoreVersion());
        }
        req_str += "Accept: */*\r\n";
        if (!has_accept_encoding) {
            req_str += "Accept-Encoding: gzip, deflate\r\n";
        }
        req_str += "Connection: close\r\n";
        for (const auto& [k, v] : extra_headers) {
            req_str += std::format("{}: {}\r\n", k, v);
        }
        if (!body.empty()) {
            req_str += std::format("Content-Length: {}\r\n", body.size());
        }
        req_str += "\r\n";

        std::vector<std::byte> out_buf(req_str.size() + body.size());
        std::memcpy(out_buf.data(), req_str.data(), req_str.size());
        if (!body.empty()) {
            std::memcpy(out_buf.data() + req_str.size(), body.data(), body.size());
        }

        std::size_t sent_total = 0;
        while (sent_total < out_buf.size()) {
            const auto slice = std::span<const std::byte>(out_buf).subspan(sent_total);
            auto res = use_tls ? std::get<TlsClientStream>(transport).Send(slice)
                               : std::get<NativeSocket>(transport).Send(slice);
            if (!res) {
                return std::unexpected(res.error());
            }
            sent_total += res->bytes;
            if (res->would_block) {
                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                if (rem.count() <= 0) {
                    return MakeError(ErrorCode::Timeout, "HTTP send timeout");
                }
                (void)poller->Update(raw_handle, PollEvents::Write);
                auto ev = poller->Poll(rem);
                if (!ev || ev->empty()) {
                    return MakeError(ErrorCode::Timeout, "HTTP send poll timeout");
                }
            }
        }

        (void)poller->Update(raw_handle, PollEvents::Read);
        std::vector<std::byte> raw_resp;
        std::array<std::byte, 16384> chunk{};
        bool eof = false;

        while (!eof && raw_resp.size() < kMaxHttpResponseBytes) {
            auto rec = use_tls ? std::get<TlsClientStream>(transport).Recv(chunk)
                               : std::get<NativeSocket>(transport).Recv(chunk);
            if (!rec) {
                return std::unexpected(rec.error());
            }
            if (rec->bytes > 0) {
                raw_resp.insert(raw_resp.end(), chunk.begin(),
                                chunk.begin() + static_cast<std::ptrdiff_t>(rec->bytes));
            }
            if (rec->closed) {
                eof = true;
                break;
            }
            if (rec->would_block) {
                std::size_t hdr_end = 0;
                if (IsHeaderComplete(raw_resp, hdr_end)) {
                    // Check if Content-Length or 0\r\n\r\n already satisfied
                    auto try_parse = ParseHttpResponse(raw_resp);
                    if (try_parse.has_value()) {
                        const auto cl_it = try_parse->headers.find("content-length");
                        if (cl_it != try_parse->headers.end()) {
                            std::size_t cl = 0;
                            auto [p, ec] =
                                std::from_chars(cl_it->second.data(),
                                                cl_it->second.data() + cl_it->second.size(), cl);
                            if (ec == std::errc{} && try_parse->body.size() >= cl) {
                                break;
                            }
                        }
                    }
                }
                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                if (rem.count() <= 0) {
                    break;
                }
                auto ev = poller->Poll(rem);
                if (!ev || ev->empty()) {
                    break;
                }
            }
        }

        auto parsed_resp = ParseHttpResponse(raw_resp);
        if (!parsed_resp) {
            return std::unexpected(parsed_resp.error());
        }

        if ((parsed_resp->status_code == 301 || parsed_resp->status_code == 302 ||
             parsed_resp->status_code == 303 || parsed_resp->status_code == 307 ||
             parsed_resp->status_code == 308) &&
            hop < max_redirects) {
            if (const auto loc_it = parsed_resp->headers.find("location");
                loc_it != parsed_resp->headers.end() && !loc_it->second.empty()) {
                if (loc_it->second.starts_with("magnet:?")) {
                    return parsed_resp;
                }
                current_url = ResolveUrlReference(current_url, loc_it->second);
                continue;
            }
        }
        return parsed_resp;
    }

    return MakeError(ErrorCode::NetworkError, "Too many HTTP redirects");
}

} // namespace harbour
