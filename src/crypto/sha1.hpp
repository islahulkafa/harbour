#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace harbour {

using Sha1Hash = std::array<std::byte, 20>;

class Sha1 {
public:
    Sha1() noexcept;

    void Update(std::span<const std::byte> data) noexcept;
    void Update(std::string_view text) noexcept;
    [[nodiscard]] Sha1Hash Finalize() noexcept;

private:
    void TransformBlock(const std::byte* block) noexcept;

    std::array<std::uint32_t, 5> state_{};
    std::array<std::byte, 64> buffer_{};
    std::uint64_t total_bits_{0};
    std::size_t buffer_used_{0};
};

[[nodiscard]] Sha1Hash Sha1Digest(std::span<const std::byte> data) noexcept;
[[nodiscard]] Sha1Hash Sha1Digest(std::string_view text) noexcept;

} // namespace harbour
