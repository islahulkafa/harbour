#include "crypto/rc4.hpp"

#include <numeric>
#include <utility>

namespace harbour {

Rc4Cipher::Rc4Cipher(std::span<const std::byte> key) noexcept {
    std::iota(sbox_.begin(), sbox_.end(), std::uint8_t{0});
    if (key.empty()) {
        return;
    }

    std::uint8_t j = 0;
    for (std::size_t idx = 0; idx < sbox_.size(); ++idx) {
        const auto key_byte = std::to_integer<std::uint8_t>(key[idx % key.size()]);
        j = static_cast<std::uint8_t>(j + sbox_[idx] + key_byte);
        std::swap(sbox_[idx], sbox_[j]);
    }
}

std::uint8_t Rc4Cipher::NextByte() noexcept {
    ++i_;
    j_ = static_cast<std::uint8_t>(j_ + sbox_[i_]);
    std::swap(sbox_[i_], sbox_[j_]);
    const auto idx = static_cast<std::uint8_t>(sbox_[i_] + sbox_[j_]);
    return sbox_[idx];
}

void Rc4Cipher::Discard(std::size_t count) noexcept {
    for (std::size_t n = 0; n < count; ++n) {
        (void)NextByte();
    }
}

void Rc4Cipher::ApplyInPlace(std::span<std::byte> data) noexcept {
    for (std::byte& b : data) {
        b ^= static_cast<std::byte>(NextByte());
    }
}

} // namespace harbour
