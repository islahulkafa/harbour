#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "net/ip_filter.hpp"
#include "platform/network_interface.hpp"
#include "session/settings.hpp"

namespace harbour {

enum class AddressFamilyFilter : std::uint8_t { Any = 0, Ipv4Only = 1, Ipv6Only = 2 };

struct HttpResponse {
    int status_code{0};
    std::map<std::string, std::string, std::less<>> headers;
    std::vector<std::byte> body;
};

[[nodiscard]] Result<HttpResponse> ParseHttpResponse(std::span<const std::byte> raw_bytes);
[[nodiscard]] std::optional<std::uint32_t> ParseRetryAfterSeconds(std::string_view value) noexcept;

class HttpClient {
public:
    [[nodiscard]] static Result<HttpResponse>
    Get(std::string_view url, std::chrono::milliseconds timeout = std::chrono::milliseconds(10000),
        int max_redirects = 3, const ProxySettings* proxy = nullptr,
        const IpFilter* ip_filter = nullptr, const BindConfig* bind_cfg = nullptr,
        AddressFamilyFilter family_filter = AddressFamilyFilter::Any, bool omit_user_agent = false);

    [[nodiscard]] static Result<HttpResponse>
    Request(std::string_view method, std::string_view url,
            const std::vector<std::pair<std::string, std::string>>& extra_headers,
            std::span<const std::byte> body,
            std::chrono::milliseconds timeout = std::chrono::milliseconds(10000),
            int max_redirects = 3, const ProxySettings* proxy = nullptr,
            const IpFilter* ip_filter = nullptr, const BindConfig* bind_cfg = nullptr,
            AddressFamilyFilter family_filter = AddressFamilyFilter::Any,
            bool omit_user_agent = false);
};

} // namespace harbour
