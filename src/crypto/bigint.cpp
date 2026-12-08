#include "crypto/bigint.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace harbour {

void BigUint::Trim() noexcept {
    while (!limbs_.empty() && limbs_.back() == 0U) {
        limbs_.pop_back();
    }
}

BigUint BigUint::FromUint64(std::uint64_t value) {
    BigUint result;
    if (value != 0ULL) {
        result.limbs_.push_back(static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
        const auto high = static_cast<std::uint32_t>(value >> 32ULL);
        if (high != 0U) {
            result.limbs_.push_back(high);
        }
    }
    return result;
}

BigUint BigUint::FromBigEndianBytes(std::span<const std::byte> bytes) {
    BigUint result;
    std::size_t first_non_zero = 0;
    while (first_non_zero < bytes.size() && bytes[first_non_zero] == std::byte{0}) {
        ++first_non_zero;
    }
    const auto trimmed = bytes.subspan(first_non_zero);
    if (trimmed.empty()) {
        return result;
    }

    const std::size_t limb_count = (trimmed.size() + 3U) / 4U;
    result.limbs_.assign(limb_count, 0U);
    for (std::size_t i = 0; i < trimmed.size(); ++i) {
        const std::size_t rev_idx = trimmed.size() - 1U - i;
        const auto val = std::to_integer<std::uint32_t>(trimmed[rev_idx]);
        result.limbs_[i / 4U] |= (val << ((i % 4U) * 8U));
    }
    result.Trim();
    return result;
}

std::vector<std::byte> BigUint::ToBigEndianBytes(std::size_t min_bytes) const {
    const std::size_t bit_len = BitLength();
    const std::size_t natural_bytes = bit_len == 0U ? 0U : (bit_len + 7U) / 8U;
    const std::size_t out_len = std::max(natural_bytes, min_bytes);
    std::vector<std::byte> out(out_len, std::byte{0});

    for (std::size_t i = 0; i < natural_bytes; ++i) {
        const std::uint32_t limb = limbs_[i / 4U];
        const auto byte_val = static_cast<std::uint8_t>((limb >> ((i % 4U) * 8U)) & 0xFFU);
        out[out_len - 1U - i] = static_cast<std::byte>(byte_val);
    }
    return out;
}

std::size_t BigUint::BitLength() const noexcept {
    if (limbs_.empty()) {
        return 0U;
    }
    return (limbs_.size() - 1U) * 32U + static_cast<std::size_t>(std::bit_width(limbs_.back()));
}

bool BigUint::TestBit(std::size_t bit_index) const noexcept {
    const std::size_t limb_idx = bit_index / 32U;
    if (limb_idx >= limbs_.size()) {
        return false;
    }
    return ((limbs_[limb_idx] >> (bit_index % 32U)) & 1U) != 0U;
}

void BigUint::SetBit(std::size_t bit_index) {
    const std::size_t limb_idx = bit_index / 32U;
    if (limb_idx >= limbs_.size()) {
        limbs_.resize(limb_idx + 1U, 0U);
    }
    limbs_[limb_idx] |= (1U << (bit_index % 32U));
}

std::strong_ordering BigUint::operator<=>(const BigUint& other) const noexcept {
    if (limbs_.size() != other.limbs_.size()) {
        return limbs_.size() <=> other.limbs_.size();
    }
    for (std::size_t i = limbs_.size(); i > 0U; --i) {
        if (limbs_[i - 1U] != other.limbs_[i - 1U]) {
            return limbs_[i - 1U] <=> other.limbs_[i - 1U];
        }
    }
    return std::strong_ordering::equal;
}

void BigUint::ShiftLeftOne() {
    std::uint32_t carry = 0U;
    for (std::uint32_t& limb : limbs_) {
        const std::uint32_t next_carry = limb >> 31U;
        limb = (limb << 1U) | carry;
        carry = next_carry;
    }
    if (carry != 0U) {
        limbs_.push_back(carry);
    }
}

void BigUint::SubtractInPlace(const BigUint& rhs) noexcept {
    std::uint64_t borrow = 0ULL;
    for (std::size_t i = 0; i < limbs_.size(); ++i) {
        const std::uint64_t sub = (i < rhs.limbs_.size() ? rhs.limbs_[i] : 0ULL) + borrow;
        if (limbs_[i] >= sub) {
            limbs_[i] = static_cast<std::uint32_t>(limbs_[i] - sub);
            borrow = 0ULL;
        } else {
            limbs_[i] = static_cast<std::uint32_t>((1ULL << 32ULL) + limbs_[i] - sub);
            borrow = 1ULL;
        }
    }
    Trim();
}

BigUint BigUint::Multiply(const BigUint& lhs, const BigUint& rhs) {
    if (lhs.IsZero() || rhs.IsZero()) {
        return {};
    }
    BigUint out;
    out.limbs_.assign(lhs.limbs_.size() + rhs.limbs_.size(), 0U);
    for (std::size_t i = 0; i < lhs.limbs_.size(); ++i) {
        std::uint64_t carry = 0ULL;
        for (std::size_t j = 0; j < rhs.limbs_.size(); ++j) {
            const std::uint64_t cur = out.limbs_[i + j] +
                static_cast<std::uint64_t>(lhs.limbs_[i]) * rhs.limbs_[j] + carry;
            out.limbs_[i + j] = static_cast<std::uint32_t>(cur & 0xFFFFFFFFULL);
            carry = cur >> 32ULL;
        }
        out.limbs_[i + rhs.limbs_.size()] += static_cast<std::uint32_t>(carry);
    }
    out.Trim();
    return out;
}

BigUint BigUint::Modulo(const BigUint& dividend, const BigUint& divisor) {
    if (divisor.IsZero()) {
        throw std::invalid_argument("BigUint::Modulo divisor cannot be zero");
    }
    if (dividend < divisor) {
        return dividend;
    }

    BigUint remainder;
    const std::size_t bits = dividend.BitLength();
    for (std::size_t i = bits; i > 0U; --i) {
        remainder.ShiftLeftOne();
        if (dividend.TestBit(i - 1U)) {
            if (remainder.limbs_.empty()) {
                remainder.limbs_.push_back(1U);
            } else {
                remainder.limbs_[0] |= 1U;
            }
        }
        if (remainder >= divisor) {
            remainder.SubtractInPlace(divisor);
        }
    }
    return remainder;
}

BigUint BigUint::ModPow(
    const BigUint& base,
    const BigUint& exponent,
    const BigUint& modulus
) {
    if (modulus.IsZero()) {
        throw std::invalid_argument("BigUint::ModPow modulus cannot be zero");
    }
    if (modulus == FromUint64(1ULL)) {
        return {};
    }

    BigUint result = FromUint64(1ULL);
    BigUint cur = Modulo(base, modulus);
    const std::size_t exp_bits = exponent.BitLength();
    for (std::size_t i = 0; i < exp_bits; ++i) {
        if (exponent.TestBit(i)) {
            result = Modulo(Multiply(result, cur), modulus);
        }
        if (i + 1U < exp_bits) {
            cur = Modulo(Multiply(cur, cur), modulus);
        }
    }
    return result;
}

} // namespace harbour
