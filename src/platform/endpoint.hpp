#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

class IpAddress {
public:
    using V4Bytes = std::array<std::uint8_t, 4>;
    using V6Bytes = std::array<std::uint8_t, 16>;

    IpAddress() noexcept : addr_(V4Bytes{0, 0, 0, 0}) {}
    explicit IpAddress(V4Bytes v4) noexcept : addr_(v4) {}
    explicit IpAddress(V6Bytes v6) noexcept : addr_(v6) {}

    [[nodiscard]] static IpAddress AnyV4() noexcept { return IpAddress(V4Bytes{0, 0, 0, 0}); }
    [[nodiscard]] static IpAddress LoopbackV4() noexcept {
        return IpAddress(V4Bytes{127, 0, 0, 1});
    }
    [[nodiscard]] static IpAddress AnyV6() noexcept { return IpAddress(V6Bytes{}); }
    [[nodiscard]] static IpAddress LoopbackV6() noexcept {
        V6Bytes b{};
        b[15] = 1;
        return IpAddress(b);
    }

    [[nodiscard]] static Result<IpAddress> Parse(std::string_view text);

    [[nodiscard]] bool IsV4() const noexcept { return std::holds_alternative<V4Bytes>(addr_); }
    [[nodiscard]] bool IsV6() const noexcept { return std::holds_alternative<V6Bytes>(addr_); }
    [[nodiscard]] const V4Bytes& AsV4() const noexcept { return std::get<V4Bytes>(addr_); }
    [[nodiscard]] const V6Bytes& AsV6() const noexcept { return std::get<V6Bytes>(addr_); }

    [[nodiscard]] std::string ToString() const;

    [[nodiscard]] bool operator==(const IpAddress&) const = default;
    [[nodiscard]] auto operator<=>(const IpAddress&) const = default;

private:
    std::variant<V4Bytes, V6Bytes> addr_;
};

struct Endpoint {
    IpAddress ip;
    std::uint16_t port{0};

    [[nodiscard]] std::string ToString() const;
    [[nodiscard]] bool operator==(const Endpoint&) const = default;
    [[nodiscard]] auto operator<=>(const Endpoint&) const = default;
};

void EnsureSocketRuntime();
[[nodiscard]] Result<std::vector<Endpoint>> ResolveHost(std::string_view host, std::uint16_t port);

} // namespace harbour
