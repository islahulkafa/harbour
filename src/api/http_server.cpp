#include "api/http_server.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <format>

namespace harbour {

namespace {

std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string_view TrimSv(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t')) {
        sv.remove_suffix(1U);
    }
    return sv;
}

std::string UrlDecode(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0U; i < sv.size(); ++i) {
        if (sv[i] == '+') {
            out.push_back(' ');
        } else if (sv[i] == '%' && i + 2U < sv.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return 10 + c - 'a';
                if (c >= 'A' && c <= 'F')
                    return 10 + c - 'A';
                return -1;
            };
            const int hi = hex(sv[i + 1U]);
            const int lo = hex(sv[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2U;
                continue;
            }
            out.push_back(sv[i]);
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

void ParseQueryString(std::string_view qs,
                      std::map<std::string, std::string, std::less<>>& out) {
    while (!qs.empty()) {
        const std::size_t amp = qs.find('&');
        const std::string_view pair = (amp == std::string_view::npos) ? qs : qs.substr(0U, amp);
        if (!pair.empty()) {
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) {
                out.insert_or_assign(UrlDecode(pair), std::string{});
            } else {
                out.insert_or_assign(UrlDecode(pair.substr(0U, eq)),
                                     UrlDecode(pair.substr(eq + 1U)));
            }
        }
        if (amp == std::string_view::npos) {
            break;
        }
        qs.remove_prefix(amp + 1U);
    }
}

} // namespace

bool ConstantTimeEqual(std::string_view a, std::string_view b) noexcept {
    volatile unsigned char diff = static_cast<unsigned char>(a.size() ^ b.size());
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0U; i < n; ++i) {
        diff = static_cast<unsigned char>(
            diff | static_cast<unsigned char>(static_cast<unsigned char>(a[i]) ^
                                              static_cast<unsigned char>(b[i])));
    }
    return diff == 0U;
}

Result<std::optional<HttpServerRequest>>
ParseHttpRequest(std::string_view raw, std::size_t& consumed, std::size_t max_body_bytes) {
    consumed = 0U;
    const std::size_t hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string_view::npos) {
        if (raw.size() > kMaxHttpRequestHeaderBytes) {
            return MakeError(ErrorCode::ProtocolError, "HTTP request headers exceed maximum size");
        }
        return std::optional<HttpServerRequest>{std::nullopt};
    }
    if (hdr_end > kMaxHttpRequestHeaderBytes) {
        return MakeError(ErrorCode::ProtocolError, "HTTP request headers exceed maximum size");
    }

    const std::string_view header_block = raw.substr(0U, hdr_end);
    const std::size_t first_crlf = header_block.find("\r\n");
    const std::string_view req_line =
        (first_crlf == std::string_view::npos) ? header_block : header_block.substr(0U, first_crlf);

    const std::size_t sp1 = req_line.find(' ');
    const std::size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos
                                                            : req_line.find(' ', sp1 + 1U);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos || sp1 == 0U ||
        sp2 == sp1 + 1U) {
        return MakeError(ErrorCode::ParseError, "Malformed HTTP request line");
    }

    HttpServerRequest req;
    req.method = std::string(req_line.substr(0U, sp1));
    req.target = std::string(req_line.substr(sp1 + 1U, sp2 - sp1 - 1U));
    const std::string_view version = req_line.substr(sp2 + 1U);
    if (!version.starts_with("HTTP/1.")) {
        return MakeError(ErrorCode::ProtocolError, "Unsupported HTTP version");
    }

    const std::size_t qpos = req.target.find('?');
    if (qpos == std::string::npos) {
        req.path = req.target;
    } else {
        req.path = req.target.substr(0U, qpos);
        ParseQueryString(std::string_view(req.target).substr(qpos + 1U), req.query);
    }

    std::size_t pos = (first_crlf == std::string_view::npos) ? header_block.size() : first_crlf + 2U;
    while (pos < header_block.size()) {
        const std::size_t next = header_block.find("\r\n", pos);
        const std::string_view line = (next == std::string_view::npos)
                                          ? header_block.substr(pos)
                                          : header_block.substr(pos, next - pos);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0U) {
            return MakeError(ErrorCode::ParseError, "Malformed HTTP header line");
        }
        std::string key = ToLowerAscii(TrimSv(line.substr(0U, colon)));
        std::string val(TrimSv(line.substr(colon + 1U)));
        req.headers.insert_or_assign(std::move(key), std::move(val));
        if (next == std::string_view::npos) {
            break;
        }
        pos = next + 2U;
    }

    std::size_t content_length = 0U;
    if (const auto cl = req.Header("content-length")) {
        std::size_t parsed_cl = 0U;
        const auto res = std::from_chars(cl->data(), cl->data() + cl->size(), parsed_cl);
        if (res.ec != std::errc{} || res.ptr != cl->data() + cl->size()) {
            return MakeError(ErrorCode::ParseError, "Invalid Content-Length header");
        }
        if (parsed_cl > max_body_bytes) {
            return MakeError(ErrorCode::OutOfRange, "HTTP request body exceeds maximum size");
        }
        content_length = parsed_cl;
    }

    const std::size_t total_len = hdr_end + 4U + content_length;
    if (raw.size() < total_len) {
        return std::optional<HttpServerRequest>{std::nullopt};
    }

    if (content_length > 0U) {
        req.body.assign(raw.substr(hdr_end + 4U, content_length));
    }
    consumed = total_len;
    return std::optional<HttpServerRequest>{std::move(req)};
}

std::string SerializeHttpResponse(const HttpServerResponse& resp, std::string_view request_path,
                                  bool close_connection) {
    std::string out;
    out.reserve(256U + resp.body.size());
    out += std::format("HTTP/1.1 {} {}\r\n"
                       "Content-Type: {}\r\n"
                       "Content-Length: {}\r\n"
                       "Connection: {}\r\n"
                       "X-Content-Type-Options: nosniff\r\n"
                       "X-Frame-Options: DENY\r\n"
                       "Referrer-Policy: no-referrer\r\n",
                       resp.status_code, resp.status_text, resp.content_type, resp.body.size(),
                       close_connection ? "close" : "keep-alive");
    if (request_path.starts_with("/api/")) {
        out += "Cache-Control: no-store\r\n";
    }
    for (const auto& [k, v] : resp.extra_headers) {
        out += k;
        out += ": ";
        out += v;
        out += "\r\n";
    }
    out += "\r\n";
    out += resp.body;
    return out;
}

HttpServer::~HttpServer() noexcept { Stop(); }

Result<void> HttpServer::Start(std::string_view bind_host, std::uint16_t port,
                               RequestHandler handler) {
    Stop();
    handler_ = std::move(handler);

    auto ip = IpAddress::Parse(bind_host.empty() ? "127.0.0.1" : bind_host);
    if (!ip) {
        return std::unexpected(ip.error());
    }
    auto sock = NativeSocket::CreateTcp(ip->IsV6());
    if (!sock) {
        return std::unexpected(sock.error());
    }
    (void)sock->SetNonBlocking(true);
    (void)sock->SetReuseAddr(true);
    if (auto b = sock->Bind(Endpoint{*ip, port}); !b) {
        return std::unexpected(b.error());
    }
    if (auto l = sock->Listen(64); !l) {
        return std::unexpected(l.error());
    }
    auto local_ep = sock->LocalEndpoint();
    if (!local_ep) {
        return std::unexpected(local_ep.error());
    }
    auto poller = Poller::Create();
    if (!poller) {
        return std::unexpected(poller.error());
    }
    if (auto a = poller->Add(sock->NativeHandle(), PollEvents::Read); !a) {
        return std::unexpected(a.error());
    }

    listener_ = std::move(*sock);
    poller_ = std::move(*poller);
    bound_port_.store(local_ep->port);
    running_.store(true);
    thread_ = std::jthread([this](std::stop_token st) { RunLoop(st); });
    return {};
}

void HttpServer::Stop() noexcept {
    if (thread_.joinable()) {
        thread_.request_stop();
        if (poller_.has_value()) {
            poller_->WakeUp();
        }
        thread_.join();
    }
    running_.store(false);
    bound_port_.store(0U);
    clients_.clear();
    listener_.reset();
    poller_.reset();
}

void HttpServer::RunLoop(std::stop_token stop_token) {
    constexpr auto kIdleTimeout = std::chrono::seconds(15);
    std::vector<std::byte> scratch(16384U);

    while (!stop_token.stop_requested()) {
        auto events_res = poller_->Poll(std::chrono::milliseconds(100));
        if (!events_res) {
            continue;
        }
        const auto now = std::chrono::steady_clock::now();

        for (const auto& ev : *events_res) {
            if (listener_.has_value() && ev.handle == listener_->NativeHandle()) {
                for (;;) {
                    auto acc = listener_->Accept();
                    if (!acc || !acc->has_value()) {
                        break;
                    }
                    auto client_sock = std::move((*acc)->first);
                    (void)client_sock.SetNonBlocking(true);
                    const NativeSocketHandle h = client_sock.NativeHandle();
                    if (poller_->Add(h, PollEvents::Read).has_value()) {
                        ClientConn cc;
                        cc.socket = std::move(client_sock);
                        cc.last_active = now;
                        clients_.emplace(h, std::move(cc));
                    }
                }
                continue;
            }

            auto it = clients_.find(ev.handle);
            if (it == clients_.end()) {
                continue;
            }
            ClientConn& conn = it->second;
            bool drop = HasEvent(ev.events, PollEvents::Error) ||
                        (HasEvent(ev.events, PollEvents::HangUp) &&
                         !HasEvent(ev.events, PollEvents::Read));

            if (!drop && HasEvent(ev.events, PollEvents::Read)) {
                for (;;) {
                    auto rd = conn.socket.Recv(scratch);
                    if (!rd) {
                        drop = true;
                        break;
                    }
                    if (rd->bytes > 0U) {
                        conn.rx_buf.append(reinterpret_cast<const char*>(scratch.data()),
                                           rd->bytes);
                        conn.last_active = now;
                    }
                    if (rd->closed) {
                        drop = true;
                        break;
                    }
                    if (rd->would_block || rd->bytes == 0U) {
                        break;
                    }
                    if (conn.rx_buf.size() >
                        kMaxHttpRequestHeaderBytes + kMaxHttpRequestBodyBytes) {
                        drop = true;
                        break;
                    }
                }

                while (!drop && !conn.rx_buf.empty()) {
                    std::size_t consumed = 0U;
                    auto parsed = ParseHttpRequest(conn.rx_buf, consumed);
                    if (!parsed) {
                        const int code =
                            (parsed.error().code == ErrorCode::OutOfRange) ? 413 : 400;
                        const std::string text =
                            (code == 413) ? "Payload Too Large" : "Bad Request";
                        HttpServerResponse err_resp;
                        err_resp.status_code = code;
                        err_resp.status_text = text;
                        err_resp.body = std::format("{{\"error\":\"{}\"}}", parsed.error().message);
                        conn.tx_buf += SerializeHttpResponse(err_resp, {}, true);
                        conn.close_after_write = true;
                        conn.rx_buf.clear();
                        break;
                    }
                    if (!parsed->has_value()) {
                        break;
                    }
                    conn.rx_buf.erase(0U, consumed);
                    const auto& req = **parsed;
                    HttpServerResponse resp =
                        handler_ ? handler_(req)
                                 : HttpServerResponse{404, "Not Found",
                                                      "application/json; charset=utf-8",
                                                      "{\"error\":\"Not found\"}", {}};
                    const auto conn_hdr = req.Header("connection");
                    const bool want_close =
                        conn_hdr.has_value() && ToLowerAscii(*conn_hdr) == "close";
                    conn.tx_buf += SerializeHttpResponse(resp, req.path, want_close);
                    if (want_close) {
                        conn.close_after_write = true;
                        break;
                    }
                }
            }

            if (!drop && !conn.tx_buf.empty()) {
                while (!conn.tx_buf.empty()) {
                    const auto span = std::as_bytes(std::span<const char>(conn.tx_buf));
                    auto wr = conn.socket.Send(span);
                    if (!wr) {
                        drop = true;
                        break;
                    }
                    if (wr->bytes > 0U) {
                        conn.tx_buf.erase(0U, wr->bytes);
                        conn.last_active = now;
                    }
                    if (wr->would_block || wr->bytes == 0U) {
                        break;
                    }
                }
                if (conn.tx_buf.empty() && conn.close_after_write) {
                    drop = true;
                }
            }

            if (drop) {
                (void)poller_->Remove(ev.handle);
                clients_.erase(it);
            } else {
                const PollEvents desired =
                    conn.tx_buf.empty() ? PollEvents::Read : (PollEvents::Read | PollEvents::Write);
                (void)poller_->Update(ev.handle, desired);
            }
        }

        for (auto it = clients_.begin(); it != clients_.end();) {
            if (now - it->second.last_active > kIdleTimeout) {
                (void)poller_->Remove(it->first);
                it = clients_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

} // namespace harbour
