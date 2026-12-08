#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "platform/endpoint.hpp"

namespace harbour {

struct IpRangeV4 {
    std::uint32_t start{0};
    std::uint32_t end{0};

    [[nodiscard]] bool operator==(const IpRangeV4&) const = default;
};

class IpFilter {
public:
    [[nodiscard]] static Result<IpFilter> Parse(std::string_view content);
    [[nodiscard]] static Result<IpFilter> LoadFromFile(const std::filesystem::path& path);

    void AddRange(std::uint32_t start_host_order, std::uint32_t end_host_order);
    void Finalize();

    [[nodiscard]] bool IsBlocked(const IpAddress& ip) const noexcept;
    [[nodiscard]] std::size_t RuleCount() const noexcept { return ranges_.size(); }
    [[nodiscard]] bool Empty() const noexcept { return ranges_.empty(); }

private:
    std::vector<IpRangeV4> ranges_;
};

} // namespace harbour
