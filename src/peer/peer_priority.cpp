#include "peer/peer_priority.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace harbour {

namespace {

constexpr std::array<std::uint32_t, 256> kCrc32cTable = []() consteval {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0U; i < 256U; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) ? (0x82F63B78U ^ (c >> 1U)) : (c >> 1U);
        }
        table[i] = c;
    }
    return table;
}();

[[nodiscard]] std::uint32_t Crc32cPorts(std::uint16_t p1, std::uint16_t p2) noexcept {
    if (p1 > p2) {
        std::swap(p1, p2);
    }
    const std::array<std::byte, 4> buf{
        static_cast<std::byte>((p1 >> 8U) & 0xFFU),
        static_cast<std::byte>(p1 & 0xFFU),
        static_cast<std::byte>((p2 >> 8U) & 0xFFU),
        static_cast<std::byte>(p2 & 0xFFU),
    };
    return Crc32c(buf);
}

} // namespace

std::uint32_t Crc32c(std::span<const std::byte> data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::byte b : data) {
        const std::uint8_t idx = static_cast<std::uint8_t>((crc ^ std::to_integer<std::uint8_t>(b)) & 0xFFU);
        crc = kCrc32cTable[idx] ^ (crc >> 8U);
    }
    return crc ^ 0xFFFFFFFFU;
}

std::uint32_t ComputePeerPriority(const Endpoint& a, const Endpoint& b) noexcept {
    if (a.ip.IsV4() && b.ip.IsV4()) {
        const auto& va = a.ip.AsV4();
        const auto& vb = b.ip.AsV4();
        if (va == vb) {
            return Crc32cPorts(a.port, b.port);
        }
        std::array<std::uint8_t, 4> mask{0xFFU, 0xFFU, 0x55U, 0x55U};
        if (va[0] == vb[0] && va[1] == vb[1]) {
            if (va[2] == vb[2]) {
                mask = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
            } else {
                mask = {0xFFU, 0xFFU, 0xFFU, 0x55U};
            }
        }
        std::array<std::uint8_t, 4> ma{};
        std::array<std::uint8_t, 4> mb{};
        for (std::size_t i = 0U; i < 4U; ++i) {
            ma[i] = static_cast<std::uint8_t>(va[i] & mask[i]);
            mb[i] = static_cast<std::uint8_t>(vb[i] & mask[i]);
        }
        if (ma > mb) {
            std::swap(ma, mb);
        }
        std::array<std::byte, 8> buf{};
        std::memcpy(buf.data(), ma.data(), 4U);
        std::memcpy(buf.data() + 4U, mb.data(), 4U);
        return Crc32c(buf);
    }

    if (a.ip.IsV6() && b.ip.IsV6()) {
        const auto& va = a.ip.AsV6();
        const auto& vb = b.ip.AsV6();
        if (va == vb) {
            return Crc32cPorts(a.port, b.port);
        }
        std::size_t prefix = 6U;
        while (prefix < 16U && va[prefix - 1U] == vb[prefix - 1U]) {
            bool all_eq = true;
            for (std::size_t i = 0U; i < prefix; ++i) {
                if (va[i] != vb[i]) {
                    all_eq = false;
                    break;
                }
            }
            if (!all_eq) {
                break;
            }
            ++prefix;
        }
        std::array<std::uint8_t, 16> ma{};
        std::array<std::uint8_t, 16> mb{};
        for (std::size_t i = 0U; i < 16U; ++i) {
            const std::uint8_t m = (i < prefix) ? 0xFFU : 0x55U;
            ma[i] = static_cast<std::uint8_t>(va[i] & m);
            mb[i] = static_cast<std::uint8_t>(vb[i] & m);
        }
        if (ma > mb) {
            std::swap(ma, mb);
        }
        std::array<std::byte, 32> buf{};
        std::memcpy(buf.data(), ma.data(), 16U);
        std::memcpy(buf.data() + 16U, mb.data(), 16U);
        return Crc32c(buf);
    }

    const Endpoint& v4_ep = a.ip.IsV4() ? a : b;
    const Endpoint& v6_ep = a.ip.IsV4() ? b : a;
    std::array<std::byte, 24> buf{};
    std::memcpy(buf.data(), v4_ep.ip.AsV4().data(), 4U);
    buf[4] = static_cast<std::byte>((v4_ep.port >> 8U) & 0xFFU);
    buf[5] = static_cast<std::byte>(v4_ep.port & 0xFFU);
    std::memcpy(buf.data() + 6U, v6_ep.ip.AsV6().data(), 16U);
    buf[22] = static_cast<std::byte>((v6_ep.port >> 8U) & 0xFFU);
    buf[23] = static_cast<std::byte>(v6_ep.port & 0xFFU);
    return Crc32c(buf);
}

} // namespace harbour
