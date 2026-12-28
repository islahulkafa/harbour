#include "net/ip_filter.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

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

void CopyFromFfi(const HarbourIpFilterData& data,
                 std::vector<IpRangeV4>& v4,
                 std::vector<IpRangeV6>& v6) {
    v4.resize(data.v4_len);
    for (std::size_t i = 0; i < data.v4_len; ++i) {
        v4[i] = IpRangeV4{data.v4[i].start, data.v4[i].end};
    }
    v6.resize(data.v6_len);
    for (std::size_t i = 0; i < data.v6_len; ++i) {
        std::memcpy(v6[i].start.data(), data.v6[i].start, 16U);
        std::memcpy(v6[i].end.data(), data.v6[i].end, 16U);
    }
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
    if (ranges_.empty() && ranges_v6_.empty()) {
        return;
    }
    std::vector<HarbourIpRangeV4> r4(ranges_.size());
    for (std::size_t i = 0; i < ranges_.size(); ++i) {
        r4[i] = HarbourIpRangeV4{ranges_[i].start, ranges_[i].end};
    }
    std::vector<HarbourIpRangeV6> r6(ranges_v6_.size());
    for (std::size_t i = 0; i < ranges_v6_.size(); ++i) {
        std::memcpy(r6[i].start, ranges_v6_[i].start.data(), 16U);
        std::memcpy(r6[i].end, ranges_v6_[i].end.data(), 16U);
    }
    ffi::ScopedIpFilterData out;
    if (harbour_rs_ip_filter_finalize(
            r4.empty() ? nullptr : r4.data(), r4.size(),
            r6.empty() ? nullptr : r6.data(), r6.size(),
            &out.raw) == HARBOUR_FFI_OK) {
        CopyFromFfi(out.raw, ranges_, ranges_v6_);
    }
}

Result<IpFilter> IpFilter::Parse(std::string_view content) {
    ffi::ScopedIpFilterData out;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        content.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(content.data());
    const auto status = harbour_rs_ip_filter_parse(ptr, content.size(), &out.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    IpFilter filter;
    CopyFromFfi(out.raw, filter.ranges_, filter.ranges_v6_);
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
