#include "dht/dht_security.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "crypto/random.hpp"
#include "crypto/sha1.hpp"
#include "peer/peer_priority.hpp"

namespace harbour {

bool IsLocalOrPrivateIp(const IpAddress& ip) noexcept {
    if (ip.IsV4()) {
        const auto& b = ip.AsV4();
        if (b[0] == 0U || b[0] == 127U || b[0] == 10U) {
            return true;
        }
        if (b[0] == 172U && (b[1] >= 16U && b[1] <= 31U)) {
            return true;
        }
        if (b[0] == 192U && b[1] == 168U) {
            return true;
        }
        if (b[0] == 169U && b[1] == 254U) {
            return true;
        }
        if (b[0] == 100U && (b[1] >= 64U && b[1] <= 127U)) {
            return true;
        }
        return false;
    }
    const auto& v6 = ip.AsV6();
    bool all_zero = true;
    for (std::size_t i = 0; i < 15U; ++i) {
        if (v6[i] != 0U) {
            all_zero = false;
            break;
        }
    }
    if (all_zero && (v6[15] == 0U || v6[15] == 1U)) {
        return true;
    }
    if ((v6[0] & 0xFEU) == 0xFCU) {
        return true;
    }
    if (v6[0] == 0xFEU && (v6[1] & 0xC0U) == 0x80U) {
        return true;
    }
    return false;
}

std::uint32_t ComputeBep42Crc(const IpAddress& ip, std::uint8_t r) noexcept {
    const std::uint8_t r_masked = r & 0x07U;
    if (ip.IsV4()) {
        static constexpr std::array<std::uint8_t, 4> kV4Mask{0x03U, 0x0FU, 0x3FU, 0xFFU};
        const auto& src = ip.AsV4();
        std::array<std::byte, 4> buf{};
        for (std::size_t i = 0; i < 4U; ++i) {
            buf[i] = static_cast<std::byte>(src[i] & kV4Mask[i]);
        }
        buf[0] = static_cast<std::byte>(std::to_integer<std::uint8_t>(buf[0]) | (r_masked << 5U));
        return Crc32c(buf);
    }

    static constexpr std::array<std::uint8_t, 8> kV6Mask{0x01U, 0x03U, 0x07U, 0x0FU,
                                                         0x1FU, 0x3FU, 0x7FU, 0xFFU};
    const auto& src = ip.AsV6();
    std::array<std::byte, 8> buf{};
    for (std::size_t i = 0; i < 8U; ++i) {
        buf[i] = static_cast<std::byte>(src[i] & kV6Mask[i]);
    }
    buf[0] = static_cast<std::byte>(std::to_integer<std::uint8_t>(buf[0]) | (r_masked << 5U));
    return Crc32c(buf);
}

NodeId GenerateBep42NodeId(const IpAddress& ip, std::optional<std::uint8_t> fixed_rand) {
    NodeId id{};
    (void)FillRandomBytes(id);
    const std::uint8_t rand_byte =
        fixed_rand.has_value() ? *fixed_rand : std::to_integer<std::uint8_t>(id[19]);
    const std::uint32_t crc = ComputeBep42Crc(ip, rand_byte & 0x07U);
    id[0] = static_cast<std::byte>((crc >> 24U) & 0xFFU);
    id[1] = static_cast<std::byte>((crc >> 16U) & 0xFFU);
    const auto third_rand = std::to_integer<std::uint8_t>(id[2]) & 0x07U;
    id[2] = static_cast<std::byte>(((crc >> 8U) & 0xF8U) | third_rand);
    id[19] = static_cast<std::byte>(rand_byte);
    return id;
}

bool VerifyBep42NodeId(const NodeId& id, const IpAddress& ip) noexcept {
    if (IsLocalOrPrivateIp(ip)) {
        return true;
    }
    const std::uint8_t r = std::to_integer<std::uint8_t>(id[19]) & 0x07U;
    const std::uint32_t crc = ComputeBep42Crc(ip, r);
    return std::to_integer<std::uint8_t>(id[0]) == ((crc >> 24U) & 0xFFU) &&
           std::to_integer<std::uint8_t>(id[1]) == ((crc >> 16U) & 0xFFU) &&
           (std::to_integer<std::uint8_t>(id[2]) & 0xF8U) == ((crc >> 8U) & 0xF8U);
}

std::uint64_t SubnetKey(const IpAddress& ip) noexcept {
    if (ip.IsV4()) {
        const auto& b = ip.AsV4();
        return (1ULL << 32U) | (static_cast<std::uint64_t>(b[0]) << 16U) |
               (static_cast<std::uint64_t>(b[1]) << 8U) | static_cast<std::uint64_t>(b[2]);
    }
    const auto& v6 = ip.AsV6();
    std::uint64_t key = (2ULL << 48U);
    for (std::size_t i = 0; i < 6U; ++i) {
        key |= static_cast<std::uint64_t>(v6[i]) << ((5U - i) * 8U);
    }
    return key;
}

std::optional<IpAddress> ExternalIpVoter::RecordVote(const IpAddress& reporter_ip,
                                                     const IpAddress& observed_ip) {
    if (IsLocalOrPrivateIp(observed_ip)) {
        return std::nullopt;
    }
    auto& reporters = votes_[observed_ip];
    reporters.insert(reporter_ip);

    const IpAddress* best_ip = nullptr;
    std::size_t best_count = 0U;
    for (const auto& [ip, set] : votes_) {
        if (set.size() > best_count) {
            best_count = set.size();
            best_ip = &ip;
        }
    }
    if (best_ip != nullptr && best_count >= quorum_) {
        if (!consensus_ip_.has_value() || *consensus_ip_ != *best_ip) {
            consensus_ip_ = *best_ip;
            return consensus_ip_;
        }
    }
    return std::nullopt;
}

void ExternalIpVoter::Clear() noexcept {
    votes_.clear();
    consensus_ip_.reset();
}

void DhtBloomFilter::SetBit(std::size_t bit_idx) noexcept {
    const std::size_t idx = bit_idx % kBitSize;
    const std::size_t byte_idx = idx / 8U;
    const std::uint8_t mask = static_cast<std::uint8_t>(1U << (idx % 8U));
    bits_[byte_idx] = static_cast<std::byte>(std::to_integer<std::uint8_t>(bits_[byte_idx]) | mask);
}

void DhtBloomFilter::Insert(const IpAddress& ip) noexcept {
    Sha1Hash digest{};
    if (ip.IsV4()) {
        const auto& v4 = ip.AsV4();
        digest = Sha1Digest(std::as_bytes(std::span<const std::uint8_t, 4>(v4)));
    } else {
        const auto& v6 = ip.AsV6();
        digest = Sha1Digest(std::as_bytes(std::span<const std::uint8_t, 16>(v6)));
    }
    const std::size_t b0 = std::to_integer<std::uint8_t>(digest[0]);
    const std::size_t b1 = std::to_integer<std::uint8_t>(digest[1]);
    const std::size_t b2 = std::to_integer<std::uint8_t>(digest[2]);
    const std::size_t b3 = std::to_integer<std::uint8_t>(digest[3]);
    SetBit((b0 | (b1 << 8U)) & 0x7FFU);
    SetBit((b2 | (b3 << 8U)) & 0x7FFU);
}

void DhtBloomFilter::Merge(const DhtBloomFilter& other) noexcept {
    for (std::size_t i = 0; i < kByteSize; ++i) {
        bits_[i] |= other.bits_[i];
    }
}

std::uint32_t DhtBloomFilter::EstimateCount() const noexcept {
    std::size_t zero_bits = 0U;
    for (std::byte b : bits_) {
        const auto inv = static_cast<std::uint8_t>(~std::to_integer<std::uint8_t>(b));
        zero_bits += static_cast<std::size_t>(std::popcount(inv));
    }
    if (zero_bits >= kBitSize) {
        return 0U;
    }
    if (zero_bits == 0U) {
        zero_bits = 1U;
    }
    const double z = static_cast<double>(zero_bits);
    const double m = static_cast<double>(kBitSize);
    const double est = std::log(z / m) / (2.0 * std::log(1.0 - 1.0 / m));
    return static_cast<std::uint32_t>(std::max<long long>(0LL, std::llround(est)));
}

std::optional<DhtBloomFilter> DhtBloomFilter::FromBytes(std::span<const std::byte> data) noexcept {
    if (data.size() != kByteSize) {
        return std::nullopt;
    }
    std::array<std::byte, kByteSize> arr{};
    std::memcpy(arr.data(), data.data(), kByteSize);
    return DhtBloomFilter(arr);
}

} // namespace harbour
