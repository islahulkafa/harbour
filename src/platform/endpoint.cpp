#include "platform/endpoint.hpp"

#include <cstring>
#include <format>
#include <mutex>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace harbour {

void EnsureSocketRuntime() {
#ifdef _WIN32
    static std::once_flag init_flag;
    std::call_once(init_flag, [] {
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}

Result<IpAddress> IpAddress::Parse(std::string_view text) {
    EnsureSocketRuntime();
    std::string buf(text);

    in_addr v4{};
    if (inet_pton(AF_INET, buf.c_str(), &v4) == 1) {
        V4Bytes bytes{};
        std::memcpy(bytes.data(), &v4, 4);
        return IpAddress(bytes);
    }

    in6_addr v6{};
    if (inet_pton(AF_INET6, buf.c_str(), &v6) == 1) {
        V6Bytes bytes{};
        std::memcpy(bytes.data(), &v6, 16);
        return IpAddress(bytes);
    }

    return MakeError(ErrorCode::InvalidArgument, std::format("Invalid IP address: {}", text));
}

std::string IpAddress::ToString() const {
    EnsureSocketRuntime();
    if (IsV4()) {
        std::array<char, INET_ADDRSTRLEN> buf{};
        in_addr addr{};
        std::memcpy(&addr, AsV4().data(), 4);
        if (inet_ntop(AF_INET, &addr, buf.data(), static_cast<socklen_t>(buf.size())) != nullptr) {
            return std::string(buf.data());
        }
        return "0.0.0.0";
    }

    std::array<char, INET6_ADDRSTRLEN> buf{};
    in6_addr addr{};
    std::memcpy(&addr, AsV6().data(), 16);
    if (inet_ntop(AF_INET6, &addr, buf.data(), static_cast<socklen_t>(buf.size())) != nullptr) {
        return std::string(buf.data());
    }
    return "::";
}

std::string Endpoint::ToString() const {
    if (ip.IsV6()) {
        return std::format("[{}]:{}", ip.ToString(), port);
    }
    return std::format("{}:{}", ip.ToString(), port);
}

Result<std::vector<Endpoint>> ResolveHost(std::string_view host, std::uint16_t port) {
    EnsureSocketRuntime();
    if (auto parsed = IpAddress::Parse(host); parsed.has_value()) {
        return std::vector<Endpoint>{Endpoint{*parsed, port}};
    }

    const std::string host_str(host);
    const std::string port_str = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* raw_res = nullptr;
    const int rc = getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &raw_res);
    if (rc != 0 || raw_res == nullptr) {
        return MakeError(ErrorCode::NetworkError,
                         std::format("DNS resolution failed for {}", host));
    }

    std::vector<Endpoint> endpoints;
    for (addrinfo* cur = raw_res; cur != nullptr; cur = cur->ai_next) {
        if (cur->ai_family == AF_INET && cur->ai_addrlen >= sizeof(sockaddr_in)) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(cur->ai_addr);
            IpAddress::V4Bytes bytes{};
            std::memcpy(bytes.data(), &sa->sin_addr, 4);
            endpoints.push_back(Endpoint{IpAddress(bytes), ntohs(sa->sin_port)});
        } else if (cur->ai_family == AF_INET6 && cur->ai_addrlen >= sizeof(sockaddr_in6)) {
            const auto* sa6 = reinterpret_cast<const sockaddr_in6*>(cur->ai_addr);
            IpAddress::V6Bytes bytes{};
            std::memcpy(bytes.data(), &sa6->sin6_addr, 16);
            endpoints.push_back(Endpoint{IpAddress(bytes), ntohs(sa6->sin6_port)});
        }
    }
    freeaddrinfo(raw_res);

    if (endpoints.empty()) {
        return MakeError(ErrorCode::NotFound, std::format("No addresses resolved for {}", host));
    }
    return endpoints;
}

} // namespace harbour
