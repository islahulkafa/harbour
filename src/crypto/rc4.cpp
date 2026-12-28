#include "crypto/rc4.hpp"

#include <cstring>

#include "harbour_ffi.h"

namespace harbour {

Rc4Cipher::Rc4Cipher(std::span<const std::byte> key) noexcept {
    HarbourRc4State st{};
    const auto* ptr =
        key.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(key.data());
    harbour_rs_rc4_init(&st, ptr, key.size());
    std::memcpy(sbox_.data(), st.sbox, sizeof(st.sbox));
    i_ = st.i;
    j_ = st.j;
}

std::uint8_t Rc4Cipher::NextByte() noexcept {
    std::byte b{0};
    ApplyInPlace(std::span<std::byte>(&b, 1U));
    return std::to_integer<std::uint8_t>(b);
}

void Rc4Cipher::Discard(std::size_t count) noexcept {
    HarbourRc4State st{};
    std::memcpy(st.sbox, sbox_.data(), sizeof(st.sbox));
    st.i = i_;
    st.j = j_;
    harbour_rs_rc4_discard(&st, count);
    std::memcpy(sbox_.data(), st.sbox, sizeof(st.sbox));
    i_ = st.i;
    j_ = st.j;
}

void Rc4Cipher::ApplyInPlace(std::span<std::byte> data) noexcept {
    HarbourRc4State st{};
    std::memcpy(st.sbox, sbox_.data(), sizeof(st.sbox));
    st.i = i_;
    st.j = j_;
    auto* ptr = data.empty() ? nullptr : reinterpret_cast<std::uint8_t*>(data.data());
    harbour_rs_rc4_apply(&st, ptr, data.size());
    std::memcpy(sbox_.data(), st.sbox, sizeof(st.sbox));
    i_ = st.i;
    j_ = st.j;
}

} // namespace harbour
