#include "crypto/sha256.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__clang__) || defined(__GNUC__))
#define HARBOUR_HAS_X86_SHANI 1
#include <immintrin.h>
#ifdef _WIN32
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace harbour {

namespace {

#ifdef HARBOUR_HAS_X86_SHANI
[[nodiscard]] bool HasShaNi() noexcept {
    static const bool supported = []() noexcept {
        int info[4]{};
#ifdef _WIN32
        __cpuid(info, 0);
        if (info[0] < 7) {
            return false;
        }
        __cpuid(info, 1);
        const bool sse41 = (info[2] & (1 << 19)) != 0;
        const bool ssse3 = (info[2] & (1 << 9)) != 0;
        if (!sse41 || !ssse3) {
            return false;
        }
        __cpuidex(info, 7, 0);
        return (info[1] & (1 << 29)) != 0;
#else
        unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
        if (__get_cpuid_max(0, nullptr) < 7) {
            return false;
        }
        __cpuid(1, eax, ebx, ecx, edx);
        if ((ecx & (1U << 19U)) == 0U || (ecx & (1U << 9U)) == 0U) {
            return false;
        }
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        return (ebx & (1U << 29U)) != 0U;
#endif
    }();
    return supported;
}
#endif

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

#ifdef HARBOUR_HAS_X86_SHANI
__attribute__((target("sha,sse4.1"))) inline void
Sha256Round4(__m128i& state0, __m128i& state1, __m128i& m0, const __m128i& m1, const __m128i& m2,
             const __m128i& m3, std::size_t k_idx, bool update_schedule) noexcept {
    const __m128i k = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&kRoundConstants[k_idx]));
    __m128i msg = _mm_add_epi32(m0, k);
    state1 = _mm_sha256rnds2_epu32(state1, state0, msg);
    if (update_schedule) {
        m0 = _mm_sha256msg1_epu32(m0, m1);
    }
    msg = _mm_shuffle_epi32(msg, 0x0E);
    state0 = _mm_sha256rnds2_epu32(state0, state1, msg);
    if (update_schedule) {
        m0 = _mm_add_epi32(m0, _mm_alignr_epi8(m3, m2, 4));
        m0 = _mm_sha256msg2_epu32(m0, m3);
    }
}

__attribute__((target("sha,sse4.1"))) void
TransformBlockShaNi(std::array<std::uint32_t, 8>& state, const std::byte* block) noexcept {
    const __m128i shuf_mask = _mm_set_epi64x(0x0c0d0e0f08090a0bULL, 0x0405060700010203ULL);
    __m128i state0 = _mm_set_epi32(static_cast<int>(state[0]), static_cast<int>(state[1]),
                                   static_cast<int>(state[4]), static_cast<int>(state[5]));
    __m128i state1 = _mm_set_epi32(static_cast<int>(state[2]), static_cast<int>(state[3]),
                                   static_cast<int>(state[6]), static_cast<int>(state[7]));
    const __m128i abef_save = state0;
    const __m128i cdgh_save = state1;

    __m128i msg0 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block)), shuf_mask);
    __m128i msg1 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 16)), shuf_mask);
    __m128i msg2 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 32)), shuf_mask);
    __m128i msg3 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 48)), shuf_mask);

    Sha256Round4(state0, state1, msg0, msg1, msg2, msg3, 0, true);
    Sha256Round4(state0, state1, msg1, msg2, msg3, msg0, 4, true);
    Sha256Round4(state0, state1, msg2, msg3, msg0, msg1, 8, true);
    Sha256Round4(state0, state1, msg3, msg0, msg1, msg2, 12, true);
    Sha256Round4(state0, state1, msg0, msg1, msg2, msg3, 16, true);
    Sha256Round4(state0, state1, msg1, msg2, msg3, msg0, 20, true);
    Sha256Round4(state0, state1, msg2, msg3, msg0, msg1, 24, true);
    Sha256Round4(state0, state1, msg3, msg0, msg1, msg2, 28, true);
    Sha256Round4(state0, state1, msg0, msg1, msg2, msg3, 32, true);
    Sha256Round4(state0, state1, msg1, msg2, msg3, msg0, 36, true);
    Sha256Round4(state0, state1, msg2, msg3, msg0, msg1, 40, true);
    Sha256Round4(state0, state1, msg3, msg0, msg1, msg2, 44, true);
    Sha256Round4(state0, state1, msg0, msg1, msg2, msg3, 48, false);
    Sha256Round4(state0, state1, msg1, msg2, msg3, msg0, 52, false);
    Sha256Round4(state0, state1, msg2, msg3, msg0, msg1, 56, false);
    Sha256Round4(state0, state1, msg3, msg0, msg1, msg2, 60, false);

    state0 = _mm_add_epi32(state0, abef_save);
    state1 = _mm_add_epi32(state1, cdgh_save);

    alignas(16) std::uint32_t out0[4]{};
    alignas(16) std::uint32_t out1[4]{};
    _mm_store_si128(reinterpret_cast<__m128i*>(out0), state0);
    _mm_store_si128(reinterpret_cast<__m128i*>(out1), state1);
    state[0] = out0[3];
    state[1] = out0[2];
    state[2] = out1[3];
    state[3] = out1[2];
    state[4] = out0[1];
    state[5] = out0[0];
    state[6] = out1[1];
    state[7] = out1[0];
}
#endif

void Sha256::TransformBlock(const std::byte* block) noexcept {
#ifdef HARBOUR_HAS_X86_SHANI
    if (HasShaNi()) {
        TransformBlockShaNi(state_, block);
        return;
    }
#endif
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
