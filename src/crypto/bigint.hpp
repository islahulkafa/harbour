#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace harbour {

class BigUint {
public:
    BigUint() = default;

    [[nodiscard]] static BigUint FromUint64(std::uint64_t value);
    [[nodiscard]] static BigUint FromBigEndianBytes(std::span<const std::byte> bytes);
    [[nodiscard]] std::vector<std::byte> ToBigEndianBytes(std::size_t min_bytes = 0) const;

    [[nodiscard]] bool IsZero() const noexcept { return limbs_.empty(); }
    [[nodiscard]] std::size_t BitLength() const noexcept;
    [[nodiscard]] bool TestBit(std::size_t bit_index) const noexcept;
    void SetBit(std::size_t bit_index);

    [[nodiscard]] static BigUint Multiply(const BigUint& lhs, const BigUint& rhs);
    [[nodiscard]] static BigUint Modulo(const BigUint& dividend, const BigUint& divisor);
    [[nodiscard]] static BigUint ModPow(
        const BigUint& base,
        const BigUint& exponent,
        const BigUint& modulus
    );

    [[nodiscard]] bool operator==(const BigUint& other) const = default;
    [[nodiscard]] std::strong_ordering operator<=>(const BigUint& other) const noexcept;

private:
    void Trim() noexcept;
    void ShiftLeftOne();
    void SubtractInPlace(const BigUint& rhs) noexcept;

    // Little-endian base 2^32 limbs
    std::vector<std::uint32_t> limbs_;
};

} // namespace harbour
