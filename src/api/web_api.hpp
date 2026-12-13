#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "api/http_server.hpp"
#include "crypto/error.hpp"
#include "session/settings.hpp"

namespace harbour {

class Session;

class WebApiController {
public:
    explicit WebApiController(Session& session);
    ~WebApiController() noexcept;

    WebApiController(const WebApiController&) = delete;
    WebApiController& operator=(const WebApiController&) = delete;
    WebApiController(WebApiController&&) = delete;
    WebApiController& operator=(WebApiController&&) = delete;

    [[nodiscard]] Result<void> ApplyConfig(const WebApiSettings& cfg);
    void Stop() noexcept;

    [[nodiscard]] bool IsRunning() const noexcept { return server_.IsRunning(); }
    [[nodiscard]] std::uint16_t Port() const noexcept { return server_.Port(); }

    [[nodiscard]] HttpServerResponse HandleRequest(const HttpServerRequest& req) const;

private:
    [[nodiscard]] bool IsAuthorized(const HttpServerRequest& req) const noexcept;
    [[nodiscard]] bool IsAllowedOrigin(const HttpServerRequest& req) const noexcept;

    Session& session_;
    WebApiSettings active_cfg_{};
    HttpServer server_;
};

[[nodiscard]] std::string GenerateRandomApiToken();

} // namespace harbour
