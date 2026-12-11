#include "net/ip_filter.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <optional>
#include <sstream>
#include <variant>

namespace harbour {

namespace {

[[nodiscard]] std::string_view Trim(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] std::optional<std::uint32_t> ParseIpv4HostU32(std::string_view sv) noexcept {
    sv = Trim(sv);
    if (sv.empty()) {
        return std::nullopt;
    }
    std::uint32_t result = 0;
    std::size_t pos = 0;
    for (int octet = 0; octet < 4; ++octet) {
        const std::size_t dot = (octet < 3) ? sv.find('.', pos) : sv.size();
        if (dot == std::string_view::npos || dot == pos) {
            return std::nullopt;
        }
        const std::string_view part = sv.substr(pos, dot - pos);
        if (part.size() > 3U) {
            return std::nullopt;
        }
        std::uint32_t val = 0;
        for (char c : part) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            val = val * 10U + static_cast<std::uint32_t>(c - '0');
        }
        if (val > 255U) {
            return std::nullopt;
        }
        result = (result << 8U) | val;
        pos = dot + 1U;
    }
    if (pos != sv.size() + 1U) {
        return std::nullopt;
    }
    return result;
}

using ParsedRange = std::variant<IpRangeV4, IpRangeV6>;

[[nodiscard]] std::optional<std::uint32_t>
ExtractMappedIpv4(const IpAddress::V6Bytes& v6) noexcept {
    for (std::size_t i = 0; i < 10U; ++i) {
        if (v6[i] != 0U) {
            return std::nullopt;
        }
    }
    if (v6[10] != 0xFFU || v6[11] != 0xFFU) {
        return std::nullopt;
    }
    return (static_cast<std::uint32_t>(v6[12]) << 24U) |
           (static_cast<std::uint32_t>(v6[13]) << 16U) |
           (static_cast<std::uint32_t>(v6[14]) << 8U) | static_cast<std::uint32_t>(v6[15]);
}

[[nodiscard]] bool IsAdjacentOrOverlappingV6(const IpAddress::V6Bytes& cur_end,
                                             const IpAddress::V6Bytes& next_start) noexcept {
    if (next_start <= cur_end) {
        return true;
    }
    IpAddress::V6Bytes plus_one = cur_end;
    bool carry = true;
    for (std::size_t i = 16U; i > 0U && carry; --i) {
        if (plus_one[i - 1U] == 0xFFU) {
            plus_one[i - 1U] = 0U;
        } else {
            ++plus_one[i - 1U];
            carry = false;
        }
    }
    return !carry && next_start == plus_one;
}

[[nodiscard]] std::optional<IpAddress::V6Bytes> ParseIpv6Bytes(std::string_view sv) noexcept {
    sv = Trim(sv);
    if (sv.empty() || sv.find(':') == std::string_view::npos) {
        return std::nullopt;
    }
    auto parsed = IpAddress::Parse(sv);
    if (!parsed || !parsed->IsV6()) {
        return std::nullopt;
    }
    return parsed->AsV6();
}

[[nodiscard]] std::optional<ParsedRange> ParseRangeOrSingle(std::string_view expr) noexcept {
    expr = Trim(expr);
    if (expr.empty()) {
        return std::nullopt;
    }

    if (const std::size_t slash = expr.find('/'); slash != std::string_view::npos) {
        const std::string_view addr_sv = Trim(expr.substr(0, slash));
        const std::string_view prefix_sv = Trim(expr.substr(slash + 1U));
        std::uint32_t prefix = 0;
        const auto [ptr, ec] =
            std::from_chars(prefix_sv.data(), prefix_sv.data() + prefix_sv.size(), prefix);
        if (ec != std::errc{} || ptr != prefix_sv.data() + prefix_sv.size()) {
            return std::nullopt;
        }

        if (const auto base4 = ParseIpv4HostU32(addr_sv)) {
            if (prefix > 32U) {
                return std::nullopt;
            }
            if (prefix == 0U) {
                return IpRangeV4{0U, 0xFFFFFFFFU};
            }
            const std::uint32_t mask = 0xFFFFFFFFU << (32U - prefix);
            const std::uint32_t start = *base4 & mask;
            const std::uint32_t end = start | (~mask);
            return IpRangeV4{start, end};
        }

        if (const auto base6 = ParseIpv6Bytes(addr_sv)) {
            if (prefix > 128U) {
                return std::nullopt;
            }
            IpAddress::V6Bytes start = *base6;
            IpAddress::V6Bytes end = *base6;
            for (std::size_t bit = prefix; bit < 128U; ++bit) {
                const std::size_t byte_idx = bit / 8U;
                const auto mask = static_cast<std::uint8_t>(1U << (7U - (bit % 8U)));
                start[byte_idx] = static_cast<std::uint8_t>(start[byte_idx] & ~mask);
                end[byte_idx] = static_cast<std::uint8_t>(end[byte_idx] | mask);
            }
            return IpRangeV6{start, end};
        }
        return std::nullopt;
    }

    if (const std::size_t dash = expr.find('-'); dash != std::string_view::npos) {
        const std::string_view lhs = expr.substr(0, dash);
        const std::string_view rhs = expr.substr(dash + 1U);
        if (const auto a4 = ParseIpv4HostU32(lhs)) {
            if (const auto b4 = ParseIpv4HostU32(rhs)) {
                return IpRangeV4{std::min(*a4, *b4), std::max(*a4, *b4)};
            }
            return std::nullopt;
        }
        if (const auto a6 = ParseIpv6Bytes(lhs)) {
            if (const auto b6 = ParseIpv6Bytes(rhs)) {
                if (*a6 <= *b6) {
                    return IpRangeV6{*a6, *b6};
                }
                return IpRangeV6{*b6, *a6};
            }
            return std::nullopt;
        }
        return std::nullopt;
    }

    if (const auto single4 = ParseIpv4HostU32(expr)) {
        return IpRangeV4{*single4, *single4};
    }
    if (const auto single6 = ParseIpv6Bytes(expr)) {
        return IpRangeV6{*single6, *single6};
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<ParsedRange> ParseLine(std::string_view line) noexcept {
    line = Trim(line);
    if (line.empty() || line.starts_with('#') || line.starts_with("//") || line.starts_with(';')) {
        return std::nullopt;
    }

    // eMule ipfilter.dat format: start_ip - end_ip , access_level , description
    if (const std::size_t comma = line.find(','); comma != std::string_view::npos) {
        if (const auto range = ParseRangeOrSingle(line.substr(0, comma))) {
            return range;
        }
    }

    if (const auto direct = ParseRangeOrSingle(line)) {
        return direct;
    }

    // PeerGuardian .p2p format: Description:start_ip-end_ip (scan left-to-right for IPv6 safety)
    std::size_t pos = 0;
    while ((pos = line.find(':', pos)) != std::string_view::npos) {
        if (const auto range = ParseRangeOrSingle(line.substr(pos + 1U))) {
            return range;
        }
        ++pos;
    }

    return std::nullopt;
}

} // namespace

void IpFilter::AddRange(std::uint32_t start_host_order, std::uint32_t end_host_order) {
    ranges_.push_back(IpRangeV4{std::min(start_host_order, end_host_order),
                                std::max(start_host_order, end_host_order)});
}

void IpFilter::AddRangeV6(const IpAddress::V6Bytes& start, const IpAddress::V6Bytes& end) {
    if (start <= end) {
        ranges_v6_.push_back(IpRangeV6{start, end});
    } else {
        ranges_v6_.push_back(IpRangeV6{end, start});
    }
}

void IpFilter::AddAddress(const IpAddress& ip) {
    if (ip.IsV4()) {
        const auto& b = ip.AsV4();
        const std::uint32_t u =
            (static_cast<std::uint32_t>(b[0]) << 24U) | (static_cast<std::uint32_t>(b[1]) << 16U) |
            (static_cast<std::uint32_t>(b[2]) << 8U) | static_cast<std::uint32_t>(b[3]);
        AddRange(u, u);
    } else {
        const auto& b6 = ip.AsV6();
        AddRangeV6(b6, b6);
    }
}

void IpFilter::Finalize() {
    if (!ranges_.empty()) {
        std::sort(ranges_.begin(), ranges_.end(), [](const IpRangeV4& a, const IpRangeV4& b) {
            if (a.start != b.start) {
                return a.start < b.start;
            }
            return a.end < b.end;
        });

        std::size_t write_idx = 0;
        for (std::size_t i = 1; i < ranges_.size(); ++i) {
            IpRangeV4& cur = ranges_[write_idx];
            const IpRangeV4& next = ranges_[i];
            if (next.start <= cur.end || (cur.end != 0xFFFFFFFFU && next.start == cur.end + 1U)) {
                cur.end = std::max(cur.end, next.end);
            } else {
                ++write_idx;
                ranges_[write_idx] = next;
            }
        }
        ranges_.resize(write_idx + 1U);
    }

    if (!ranges_v6_.empty()) {
        std::sort(ranges_v6_.begin(), ranges_v6_.end(), [](const IpRangeV6& a, const IpRangeV6& b) {
            if (a.start != b.start) {
                return a.start < b.start;
            }
            return a.end < b.end;
        });

        std::size_t write_idx = 0;
        for (std::size_t i = 1; i < ranges_v6_.size(); ++i) {
            IpRangeV6& cur = ranges_v6_[write_idx];
            const IpRangeV6& next = ranges_v6_[i];
            if (IsAdjacentOrOverlappingV6(cur.end, next.start)) {
                cur.end = std::max(cur.end, next.end);
            } else {
                ++write_idx;
                ranges_v6_[write_idx] = next;
            }
        }
        ranges_v6_.resize(write_idx + 1U);
    }
}

Result<IpFilter> IpFilter::Parse(std::string_view content) {
    IpFilter filter;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t nl = content.find('\n', pos);
        const std::string_view line =
            nl == std::string_view::npos ? content.substr(pos) : content.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? content.size() : nl + 1U;
        if (const auto range = ParseLine(line)) {
            if (const auto* r4 = std::get_if<IpRangeV4>(&*range)) {
                filter.ranges_.push_back(*r4);
            } else if (const auto* r6 = std::get_if<IpRangeV6>(&*range)) {
                filter.ranges_v6_.push_back(*r6);
            }
        }
    }
    filter.Finalize();
    return filter;
}

Result<IpFilter> IpFilter::LoadFromFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return MakeError(ErrorCode::NotFound, "Unable to open IP blocklist file");
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return Parse(ss.str());
}

bool IpFilter::IsBlocked(const IpAddress& ip) const noexcept {
    auto is_v4_blocked = [&](std::uint32_t addr) noexcept -> bool {
        if (ranges_.empty()) {
            return false;
        }
        const auto it = std::upper_bound(
            ranges_.begin(), ranges_.end(), addr,
            [](std::uint32_t val, const IpRangeV4& range) { return val < range.start; });
        if (it == ranges_.begin()) {
            return false;
        }
        const auto& candidate = *std::prev(it);
        return addr >= candidate.start && addr <= candidate.end;
    };

    if (ip.IsV4()) {
        const auto& bytes = ip.AsV4();
        const std::uint32_t addr = (static_cast<std::uint32_t>(bytes[0]) << 24U) |
                                   (static_cast<std::uint32_t>(bytes[1]) << 16U) |
                                   (static_cast<std::uint32_t>(bytes[2]) << 8U) |
                                   static_cast<std::uint32_t>(bytes[3]);
        return is_v4_blocked(addr);
    }

    const auto& v6 = ip.AsV6();
    if (!ranges_v6_.empty()) {
        const auto it = std::upper_bound(ranges_v6_.begin(), ranges_v6_.end(), v6,
                                         [](const IpAddress::V6Bytes& val, const IpRangeV6& range) {
                                             return val < range.start;
                                         });
        if (it != ranges_v6_.begin()) {
            const auto& candidate = *std::prev(it);
            if (v6 >= candidate.start && v6 <= candidate.end) {
                return true;
            }
        }
    }
    if (const auto mapped_v4 = ExtractMappedIpv4(v6); mapped_v4.has_value()) {
        return is_v4_blocked(*mapped_v4);
    }
    return false;
}

} // namespace harbour
