#include "net/ip_filter.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <optional>
#include <sstream>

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

[[nodiscard]] std::optional<IpRangeV4> ParseRangeOrSingle(std::string_view expr) noexcept {
    expr = Trim(expr);
    if (expr.empty()) {
        return std::nullopt;
    }

    if (const std::size_t slash = expr.find('/'); slash != std::string_view::npos) {
        const auto base = ParseIpv4HostU32(expr.substr(0, slash));
        if (!base) {
            return std::nullopt;
        }
        const std::string_view prefix_sv = Trim(expr.substr(slash + 1U));
        std::uint32_t prefix = 0;
        const auto [ptr, ec] =
            std::from_chars(prefix_sv.data(), prefix_sv.data() + prefix_sv.size(), prefix);
        if (ec != std::errc{} || ptr != prefix_sv.data() + prefix_sv.size() || prefix > 32U) {
            return std::nullopt;
        }
        if (prefix == 0U) {
            return IpRangeV4{0U, 0xFFFFFFFFU};
        }
        const std::uint32_t mask = 0xFFFFFFFFU << (32U - prefix);
        const std::uint32_t start = *base & mask;
        const std::uint32_t end = start | (~mask);
        return IpRangeV4{start, end};
    }

    if (const std::size_t dash = expr.find('-'); dash != std::string_view::npos) {
        const auto a = ParseIpv4HostU32(expr.substr(0, dash));
        const auto b = ParseIpv4HostU32(expr.substr(dash + 1U));
        if (!a || !b) {
            return std::nullopt;
        }
        return IpRangeV4{std::min(*a, *b), std::max(*a, *b)};
    }

    if (const auto single = ParseIpv4HostU32(expr)) {
        return IpRangeV4{*single, *single};
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<IpRangeV4> ParseLine(std::string_view line) noexcept {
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

    // PeerGuardian .p2p format: Description:start_ip-end_ip
    if (const std::size_t colon = line.rfind(':'); colon != std::string_view::npos) {
        if (const auto range = ParseRangeOrSingle(line.substr(colon + 1U))) {
            return range;
        }
    }

    return ParseRangeOrSingle(line);
}

} // namespace

void IpFilter::AddRange(std::uint32_t start_host_order, std::uint32_t end_host_order) {
    ranges_.push_back(
        IpRangeV4{
            std::min(start_host_order, end_host_order),
            std::max(start_host_order, end_host_order)
        }
    );
}

void IpFilter::Finalize() {
    if (ranges_.empty()) {
        return;
    }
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

Result<IpFilter> IpFilter::Parse(std::string_view content) {
    IpFilter filter;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t nl = content.find('\n', pos);
        const std::string_view line = nl == std::string_view::npos
            ? content.substr(pos)
            : content.substr(pos, nl - pos);
        pos = nl == std::string_view::npos ? content.size() : nl + 1U;
        if (const auto range = ParseLine(line)) {
            filter.ranges_.push_back(*range);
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
    if (ranges_.empty() || !ip.IsV4()) {
        return false;
    }
    const auto& bytes = ip.AsV4();
    const std::uint32_t addr =
        (static_cast<std::uint32_t>(bytes[0]) << 24U) |
        (static_cast<std::uint32_t>(bytes[1]) << 16U) |
        (static_cast<std::uint32_t>(bytes[2]) << 8U) |
        static_cast<std::uint32_t>(bytes[3]);
    const auto it = std::upper_bound(
        ranges_.begin(),
        ranges_.end(),
        addr,
        [](std::uint32_t val, const IpRangeV4& range) { return val < range.start; }
    );
    if (it == ranges_.begin()) {
        return false;
    }
    const auto& candidate = *std::prev(it);
    return addr >= candidate.start && addr <= candidate.end;
}

} // namespace harbour
