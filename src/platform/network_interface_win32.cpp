#include "platform/network_interface.hpp"

// clang-format off
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
// clang-format on

#include <cstring>
#include <vector>

namespace harbour {

namespace {

[[nodiscard]] std::string WideToUtf8(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace

std::vector<NetworkInterfaceInfo> EnumerateNetworkInterfaces() {
    std::vector<NetworkInterfaceInfo> out;
    ULONG buf_len = 16384U;
    std::vector<std::byte> buf(buf_len);
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;

    for (int attempt = 0; attempt < 3; ++attempt) {
        auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        const ULONG rc = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addrs, &buf_len);
        if (rc == ERROR_BUFFER_OVERFLOW) {
            buf.resize(buf_len);
            continue;
        }
        if (rc != NO_ERROR) {
            return out;
        }

        for (const IP_ADAPTER_ADDRESSES* cur = addrs; cur != nullptr; cur = cur->Next) {
            NetworkInterfaceInfo info;
            info.name = WideToUtf8(cur->FriendlyName);
            info.description = WideToUtf8(cur->Description);
            info.is_up = (cur->OperStatus == IfOperStatusUp);
            info.is_loopback = (cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK);

            std::optional<IpAddress> fallback_v6;
            for (const IP_ADAPTER_UNICAST_ADDRESS* ua = cur->FirstUnicastAddress; ua != nullptr;
                 ua = ua->Next) {
                if (ua->Address.lpSockaddr == nullptr) {
                    continue;
                }
                const int fam = ua->Address.lpSockaddr->sa_family;
                if (fam == AF_INET && !info.ipv4.has_value()) {
                    const auto* sa4 = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
                    IpAddress::V4Bytes v4{};
                    std::memcpy(v4.data(), &sa4->sin_addr, 4U);
                    info.ipv4 = IpAddress(v4);
                } else if (fam == AF_INET6) {
                    const auto* sa6 = reinterpret_cast<const sockaddr_in6*>(ua->Address.lpSockaddr);
                    IpAddress::V6Bytes v6{};
                    std::memcpy(v6.data(), &sa6->sin6_addr, 16U);
                    const IpAddress ip6(v6);
                    if (!IN6_IS_ADDR_LINKLOCAL(&sa6->sin6_addr) && !info.ipv6.has_value()) {
                        info.ipv6 = ip6;
                    } else if (!fallback_v6.has_value()) {
                        fallback_v6 = ip6;
                    }
                }
            }
            if (!info.ipv6.has_value()) {
                info.ipv6 = fallback_v6;
            }
            if (!info.name.empty()) {
                out.push_back(std::move(info));
            }
        }
        break;
    }
    return out;
}

BoundInterfaceState ResolveBoundInterface(std::string_view interface_name,
                                          std::span<const NetworkInterfaceInfo> interfaces) {
    if (interface_name.empty()) {
        return BoundInterfaceState{false, true, std::nullopt, std::nullopt};
    }
    for (const auto& iface : interfaces) {
        if (iface.name == interface_name) {
            const bool has_ip = iface.ipv4.has_value() || iface.ipv6.has_value();
            if (iface.is_up && has_ip) {
                return BoundInterfaceState{true, true, iface.ipv4, iface.ipv6};
            }
            return BoundInterfaceState{true, false, std::nullopt, std::nullopt};
        }
    }
    return BoundInterfaceState{true, false, std::nullopt, std::nullopt};
}

} // namespace harbour
