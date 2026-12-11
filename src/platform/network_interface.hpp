#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "platform/endpoint.hpp"

namespace harbour {

struct NetworkInterfaceInfo {
    std::string name;
    std::string description;
    bool is_up{false};
    bool is_loopback{false};
    std::optional<IpAddress> ipv4;
    std::optional<IpAddress> ipv6;

    [[nodiscard]] bool operator==(const NetworkInterfaceInfo&) const = default;
};

struct BoundInterfaceState {
    bool requested{false};
    bool available{false};
    std::optional<IpAddress> ipv4;
    std::optional<IpAddress> ipv6;

    [[nodiscard]] bool operator==(const BoundInterfaceState&) const = default;
};

struct BindConfig {
    bool restricted{false};
    std::optional<IpAddress> ipv4;
    std::optional<IpAddress> ipv6;

    [[nodiscard]] bool IsBlocked() const noexcept {
        return restricted && !ipv4.has_value() && !ipv6.has_value();
    }

    [[nodiscard]] std::optional<IpAddress> ForFamily(bool is_v6) const noexcept {
        return is_v6 ? ipv6 : ipv4;
    }

    [[nodiscard]] bool operator==(const BindConfig&) const = default;
};

[[nodiscard]] std::vector<NetworkInterfaceInfo> EnumerateNetworkInterfaces();

[[nodiscard]] BoundInterfaceState
ResolveBoundInterface(std::string_view interface_name,
                      std::span<const NetworkInterfaceInfo> interfaces);

} // namespace harbour
