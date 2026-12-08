#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace harbour {

using Sha256Hash = std::array<std::byte, 32>;

class Sha256 {
public:
    Sha256() noexcept;

    void Update(std::span<const std::byte> data) noexcept;
    void Update(std::string_view text) noexcept;
    [[nodiscard]] Sha256Hash Finalize() noexcept;

private:
    void TransformBlock(const std::byte* block) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::byte, 64> buffer_{};
    std::uint64_t total_bits_{0};
    std::size_t buffer_used_{0};
};

[[nodiscard]] Sha256Hash Sha256Digest(std::span<const std::byte> data) noexcept;
[[nodiscard]] Sha256Hash Sha256Digest(std::string_view text) noexcept;

} // namespace harbour
