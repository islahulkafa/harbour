#include "crypto/sha1.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace harbour {

namespace {

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

constexpr void WriteBe32(std::byte* p, std::uint32_t val) noexcept {
    p[0] = static_cast<std::byte>((val >> 24U) & 0xFFU);
    p[1] = static_cast<std::byte>((val >> 16U) & 0xFFU);
    p[2] = static_cast<std::byte>((val >> 8U) & 0xFFU);
    p[3] = static_cast<std::byte>(val & 0xFFU);
}

} // namespace

Sha1::Sha1() noexcept {
    state_ = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
}

void Sha1::Update(std::string_view text) noexcept {
    Update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

void Sha1::Update(std::span<const std::byte> data) noexcept {
    total_bits_ += static_cast<std::uint64_t>(data.size()) * 8ULL;

    std::size_t offset = 0;
    if (buffer_used_ > 0) {
        const std::size_t copy_len = std::min(data.size(), buffer_.size() - buffer_used_);
        std::memcpy(buffer_.data() + buffer_used_, data.data(), copy_len);
        buffer_used_ += copy_len;
        offset += copy_len;

        if (buffer_used_ == buffer_.size()) {
            TransformBlock(buffer_.data());
            buffer_used_ = 0;
        }
    }

    while (offset + buffer_.size() <= data.size()) {
        TransformBlock(data.data() + offset);
        offset += buffer_.size();
    }

    if (offset < data.size()) {
        const std::size_t rem = data.size() - offset;
        std::memcpy(buffer_.data(), data.data() + offset, rem);
        buffer_used_ = rem;
    }
}

Sha1Hash Sha1::Finalize() noexcept {
    const std::uint64_t bit_len = total_bits_;

    buffer_[buffer_used_++] = std::byte{0x80};
    if (buffer_used_ > 56U) {
        std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_used_), buffer_.end(), std::byte{0});
        TransformBlock(buffer_.data());
        buffer_used_ = 0;
    }

    std::fill(
        buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_used_),
        buffer_.begin() + 56,
        std::byte{0}
    );

    WriteBe32(buffer_.data() + 56, static_cast<std::uint32_t>(bit_len >> 32U));
    WriteBe32(buffer_.data() + 60, static_cast<std::uint32_t>(bit_len & 0xFFFFFFFFU));
    TransformBlock(buffer_.data());

    Sha1Hash digest{};
    for (std::size_t i = 0; i < state_.size(); ++i) {
        WriteBe32(digest.data() + i * 4U, state_[i]);
    }
    return digest;
}

void Sha1::TransformBlock(const std::byte* block) noexcept {
    std::array<std::uint32_t, 80> w{};
    for (std::size_t i = 0; i < 16U; ++i) {
        w[i] = ReadBe32(block + i * 4U);
    }
    for (std::size_t i = 16U; i < 80U; ++i) {
        w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    std::uint32_t a = state_[0];
    std::uint32_t b = state_[1];
    std::uint32_t c = state_[2];
    std::uint32_t d = state_[3];
    std::uint32_t e = state_[4];

    for (std::size_t i = 0; i < 80U; ++i) {
        std::uint32_t f = 0;
        std::uint32_t k = 0;
        if (i < 20U) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999U;
        } else if (i < 40U) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        } else if (i < 60U) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }

        const std::uint32_t temp = std::rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = temp;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
}

Sha1Hash Sha1Digest(std::span<const std::byte> data) noexcept {
    Sha1 hasher;
    hasher.Update(data);
    return hasher.Finalize();
}

Sha1Hash Sha1Digest(std::string_view text) noexcept {
    Sha1 hasher;
    hasher.Update(text);
    return hasher.Finalize();
}

} // namespace harbour
