#include "crypto/sha256.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace harbour {

namespace {

constexpr std::array<std::uint32_t, 64> kRoundConstants = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U, 0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U, 0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U, 0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U, 0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
};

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

Sha256::Sha256() noexcept {
    state_ = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U
    };
}

void Sha256::Update(std::string_view text) noexcept {
    Update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

void Sha256::Update(std::span<const std::byte> data) noexcept {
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

Sha256Hash Sha256::Finalize() noexcept {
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

    Sha256Hash digest{};
    for (std::size_t i = 0; i < state_.size(); ++i) {
        WriteBe32(digest.data() + i * 4U, state_[i]);
    }
    return digest;
}

void Sha256::TransformBlock(const std::byte* block) noexcept {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16U; ++i) {
        w[i] = ReadBe32(block + i * 4U);
    }
    for (std::size_t i = 16U; i < 64U; ++i) {
        const std::uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
        const std::uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = state_[0];
    std::uint32_t b = state_[1];
    std::uint32_t c = state_[2];
    std::uint32_t d = state_[3];
    std::uint32_t e = state_[4];
    std::uint32_t f = state_[5];
    std::uint32_t g = state_[6];
    std::uint32_t h = state_[7];

    for (std::size_t i = 0; i < 64U; ++i) {
        const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const std::uint32_t ch = (e & f) ^ ((~e) & g);
        const std::uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
        const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

Sha256Hash Sha256Digest(std::span<const std::byte> data) noexcept {
    Sha256 hasher;
    hasher.Update(data);
    return hasher.Finalize();
}

Sha256Hash Sha256Digest(std::string_view text) noexcept {
    Sha256 hasher;
    hasher.Update(text);
    return hasher.Finalize();
}

} // namespace harbour
