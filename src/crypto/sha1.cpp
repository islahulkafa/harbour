#include "crypto/sha1.hpp"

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
        const int max_leaf = info[0];
        if (max_leaf < 7) {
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

__attribute__((target("sha,sse4.1"))) void
TransformBlockShaNi(std::array<std::uint32_t, 5>& state, const std::byte* block) noexcept {
    const __m128i shuf_mask = _mm_set_epi64x(0x0001020304050607ULL, 0x08090a0b0c0d0e0fULL);
    __m128i abcd = _mm_set_epi32(static_cast<int>(state[0]), static_cast<int>(state[1]),
                                 static_cast<int>(state[2]), static_cast<int>(state[3]));
    __m128i e0 = _mm_set_epi32(static_cast<int>(state[4]), 0, 0, 0);
    const __m128i abcd_save = abcd;
    const __m128i e0_save = e0;

    __m128i msg0 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block)), shuf_mask);
    __m128i msg1 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 16)), shuf_mask);
    __m128i msg2 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 32)), shuf_mask);
    __m128i msg3 = _mm_shuffle_epi8(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 48)), shuf_mask);

    __m128i e1 = _mm_add_epi32(e0, msg0);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);

    e1 = _mm_sha1nexte_epu32(e0, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg0 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg0, msg1), msg2), msg3);

    e1 = _mm_sha1nexte_epu32(e0, msg2);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg1 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg1, msg2), msg3), msg0);

    e1 = _mm_sha1nexte_epu32(e0, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg2 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg2, msg3), msg0), msg1);

    e1 = _mm_sha1nexte_epu32(e0, msg0);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg3 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg3, msg0), msg1), msg2);

    e1 = _mm_sha1nexte_epu32(e0, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
    msg0 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg0, msg1), msg2), msg3);

    e1 = _mm_sha1nexte_epu32(e0, msg2);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
    msg1 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg1, msg2), msg3), msg0);

    e1 = _mm_sha1nexte_epu32(e0, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
    msg2 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg2, msg3), msg0), msg1);

    e1 = _mm_sha1nexte_epu32(e0, msg0);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
    msg3 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg3, msg0), msg1), msg2);

    e1 = _mm_sha1nexte_epu32(e0, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 1);
    msg0 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg0, msg1), msg2), msg3);

    e1 = _mm_sha1nexte_epu32(e0, msg2);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
    msg1 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg1, msg2), msg3), msg0);

    e1 = _mm_sha1nexte_epu32(e0, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
    msg2 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg2, msg3), msg0), msg1);

    e1 = _mm_sha1nexte_epu32(e0, msg0);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
    msg3 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg3, msg0), msg1), msg2);

    e1 = _mm_sha1nexte_epu32(e0, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
    msg0 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg0, msg1), msg2), msg3);

    e1 = _mm_sha1nexte_epu32(e0, msg2);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 2);
    msg1 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg1, msg2), msg3), msg0);

    e1 = _mm_sha1nexte_epu32(e0, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);
    msg2 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg2, msg3), msg0), msg1);

    e1 = _mm_sha1nexte_epu32(e0, msg0);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);
    msg3 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(msg3, msg0), msg1), msg2);

    e1 = _mm_sha1nexte_epu32(e0, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);

    e1 = _mm_sha1nexte_epu32(e0, msg2);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);

    e1 = _mm_sha1nexte_epu32(e0, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);

    e0 = _mm_sha1nexte_epu32(e0, _mm_setzero_si128());
    abcd = _mm_add_epi32(abcd, abcd_save);
    e0 = _mm_add_epi32(e0, e0_save);

    alignas(16) std::uint32_t out_abcd[4]{};
    _mm_store_si128(reinterpret_cast<__m128i*>(out_abcd), abcd);
    state[0] = out_abcd[3];
    state[1] = out_abcd[2];
    state[2] = out_abcd[1];
    state[3] = out_abcd[0];
    state[4] = static_cast<std::uint32_t>(_mm_extract_epi32(e0, 3));
}
#endif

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
#ifdef HARBOUR_HAS_X86_SHANI
    if (HasShaNi()) {
        TransformBlockShaNi(state_, block);
        return;
    }
#endif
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
