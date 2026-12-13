#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "crypto/error.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"

namespace harbour {

inline constexpr std::size_t kMaxHttpRequestHeaderBytes = 64ULL * 1024ULL;
inline constexpr std::size_t kMaxHttpRequestBodyBytes = 8ULL * 1024ULL * 1024ULL;

struct HttpServerRequest {
    std::string method;
    std::string target;
    std::string path;
    std::map<std::string, std::string, std::less<>> query;
    std::map<std::string, std::string, std::less<>> headers;
    std::string body;

    [[nodiscard]] std::optional<std::string_view> Header(std::string_view lower_name) const noexcept {
        if (const auto it = headers.find(lower_name); it != headers.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::string_view> QueryParam(std::string_view name) const noexcept {
        if (const auto it = query.find(name); it != query.end()) {
            return it->second;
        }
        return std::nullopt;
    }
};

struct HttpServerResponse {
    int status_code{200};
    std::string status_text{"OK"};
    std::string content_type{"application/json; charset=utf-8"};
    std::string body;
    std::vector<std::pair<std::string, std::string>> extra_headers;
};

[[nodiscard]] Result<std::optional<HttpServerRequest>>
ParseHttpRequest(std::string_view raw, std::size_t& consumed,
                 std::size_t max_body_bytes = kMaxHttpRequestBodyBytes);

[[nodiscard]] std::string SerializeHttpResponse(const HttpServerResponse& resp,
                                                std::string_view request_path = {},
                                                bool close_connection = true);

[[nodiscard]] bool ConstantTimeEqual(std::string_view a, std::string_view b) noexcept;

class HttpServer {
public:
    using RequestHandler = std::function<HttpServerResponse(const HttpServerRequest&)>;

    HttpServer() = default;
    ~HttpServer() noexcept;

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;
    HttpServer(HttpServer&&) = delete;
    HttpServer& operator=(HttpServer&&) = delete;

    [[nodiscard]] Result<void> Start(std::string_view bind_host, std::uint16_t port,
                                     RequestHandler handler);
    void Stop() noexcept;

    [[nodiscard]] bool IsRunning() const noexcept { return running_.load(); }
    [[nodiscard]] std::uint16_t Port() const noexcept { return bound_port_.load(); }

private:
    struct ClientConn {
        NativeSocket socket;
        std::string rx_buf;
        std::string tx_buf;
        bool close_after_write{false};
        std::chrono::steady_clock::time_point last_active{std::chrono::steady_clock::now()};
    };

    void RunLoop(std::stop_token stop_token);

    RequestHandler handler_;
    std::optional<Poller> poller_;
    std::optional<NativeSocket> listener_;
    std::map<NativeSocketHandle, ClientConn> clients_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint16_t> bound_port_{0};
    std::jthread thread_;
};

} // namespace harbour
