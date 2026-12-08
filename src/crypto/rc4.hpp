#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace harbour {

class Rc4Cipher {
public:
    explicit Rc4Cipher(std::span<const std::byte> key) noexcept;

    void Discard(std::size_t count) noexcept;
    void ApplyInPlace(std::span<std::byte> data) noexcept;

private:
    std::uint8_t NextByte() noexcept;

    std::array<std::uint8_t, 256> sbox_{};
    std::uint8_t i_{0};
    std::uint8_t j_{0};
};

} // namespace harbour
