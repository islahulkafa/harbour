#include "core/inflate.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace harbour {

namespace {

constexpr std::size_t kMaxBits = 15U;
constexpr std::size_t kMaxLitSyms = 288U;
constexpr std::size_t kMaxDistSyms = 32U;

struct BitReader {
    std::span<const std::byte> data;
    std::size_t byte_pos{0};
    std::uint64_t bit_buf{0};
    std::uint32_t bit_count{0};

    void Fill(std::uint32_t needed) noexcept {
        while (bit_count < needed && byte_pos < data.size()) {
            bit_buf |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[byte_pos++]))
                       << bit_count;
            bit_count += 8U;
        }
    }

    [[nodiscard]] bool ReadBits(std::uint32_t n, std::uint32_t& out) noexcept {
        if (n == 0U) {
            out = 0U;
            return true;
        }
        Fill(n);
        if (bit_count < n) {
            return false;
        }
        out = static_cast<std::uint32_t>(bit_buf & ((1ULL << n) - 1ULL));
        bit_buf >>= n;
        bit_count -= n;
        return true;
    }

    void AlignToByte() noexcept {
        const std::uint32_t drop = bit_count & 7U;
        bit_buf >>= drop;
        bit_count -= drop;
    }

    [[nodiscard]] bool ReadAlignedBytes(std::size_t n, std::span<const std::byte>& out) noexcept {
        AlignToByte();
        const std::size_t buffered_bytes = bit_count / 8U;
        if (buffered_bytes > byte_pos) {
            return false;
        }
        byte_pos -= buffered_bytes;
        bit_buf = 0U;
        bit_count = 0U;
        if (n > data.size() - byte_pos) {
            return false;
        }
        out = data.subspan(byte_pos, n);
        byte_pos += n;
        return true;
    }

    [[nodiscard]] std::size_t RemainingAlignedOffset() const noexcept {
        const std::size_t buffered_bytes = bit_count / 8U;
        return (buffered_bytes <= byte_pos) ? (byte_pos - buffered_bytes) : byte_pos;
    }
};

struct HuffmanTable {
    std::array<std::uint16_t, kMaxBits + 1U> counts{};
    std::array<std::uint16_t, kMaxLitSyms> symbols{};

    [[nodiscard]] bool Build(std::span<const std::uint8_t> lengths) noexcept {
        if (lengths.size() > symbols.size()) {
            return false;
        }
        counts.fill(0U);
        for (std::uint8_t len : lengths) {
            if (len > kMaxBits) {
                return false;
            }
            ++counts[len];
        }
        if (counts[0] == lengths.size()) {
            return true;
        }
        int left = 1;
        for (std::size_t len = 1U; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= static_cast<int>(counts[len]);
            if (left < 0) {
                return false;
            }
        }
        std::array<std::uint16_t, kMaxBits + 1U> offsets{};
        for (std::size_t len = 1U; len < kMaxBits; ++len) {
            offsets[len + 1U] = static_cast<std::uint16_t>(offsets[len] + counts[len]);
        }
        for (std::size_t sym = 0U; sym < lengths.size(); ++sym) {
            const std::uint8_t len = lengths[sym];
            if (len != 0U) {
                symbols[offsets[len]++] = static_cast<std::uint16_t>(sym);
            }
        }
        return true;
    }

    [[nodiscard]] bool Decode(BitReader& br, std::uint16_t& out_sym) const noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (std::size_t len = 1U; len <= kMaxBits; ++len) {
            std::uint32_t bit = 0U;
            if (!br.ReadBits(1U, bit)) {
                return false;
            }
            code |= static_cast<int>(bit);
            const int count = static_cast<int>(counts[len]);
            if (code - count < first) {
                out_sym = symbols[static_cast<std::size_t>(index + (code - first))];
                return true;
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

[[nodiscard]] Result<void> InflateBlocks(BitReader& br, std::vector<std::byte>& out,
                                         std::size_t max_output_bytes) {
    static constexpr std::array<std::uint16_t, 29> kLenBase{
        3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr std::array<std::uint8_t, 29> kLenExtra{
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr std::array<std::uint16_t, 30> kDistBase{
        1,    2,    3,    4,    5,    7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
        193,  257,  385,  513,  769,  1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr std::array<std::uint8_t, 30> kDistExtra{
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr std::array<std::uint8_t, 19> kCodeOrder{
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    std::uint32_t bfinal = 0U;
    do {
        std::uint32_t btype = 0U;
        if (!br.ReadBits(1U, bfinal) || !br.ReadBits(2U, btype)) {
            return MakeError(ErrorCode::ParseError, "Truncated deflate block header");
        }
        if (btype == 0U) {
            std::span<const std::byte> hdr;
            if (!br.ReadAlignedBytes(4U, hdr)) {
                return MakeError(ErrorCode::ParseError, "Truncated stored deflate block");
            }
            const auto len = static_cast<std::uint16_t>(
                std::to_integer<std::uint8_t>(hdr[0]) |
                (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(hdr[1])) << 8U));
            const auto nlen = static_cast<std::uint16_t>(
                std::to_integer<std::uint8_t>(hdr[2]) |
                (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(hdr[3])) << 8U));
            if (static_cast<std::uint16_t>(len ^ 0xFFFFU) != nlen) {
                return MakeError(ErrorCode::ParseError, "Corrupt stored deflate block length");
            }
            if (len > max_output_bytes || out.size() > max_output_bytes - len) {
                return MakeError(ErrorCode::InvalidArgument, "Inflated output exceeds limit");
            }
            std::span<const std::byte> payload;
            if (!br.ReadAlignedBytes(len, payload)) {
                return MakeError(ErrorCode::ParseError, "Truncated stored deflate payload");
            }
            out.insert(out.end(), payload.begin(), payload.end());
            continue;
        }
        if (btype == 3U) {
            return MakeError(ErrorCode::ParseError, "Invalid deflate block type");
        }

        HuffmanTable lit_tab;
        HuffmanTable dist_tab;
        if (btype == 1U) {
            std::array<std::uint8_t, kMaxLitSyms> lit_lens{};
            for (std::size_t i = 0; i <= 143U; ++i)
                lit_lens[i] = 8U;
            for (std::size_t i = 144U; i <= 255U; ++i)
                lit_lens[i] = 9U;
            for (std::size_t i = 256U; i <= 279U; ++i)
                lit_lens[i] = 7U;
            for (std::size_t i = 280U; i <= 287U; ++i)
                lit_lens[i] = 8U;
            std::array<std::uint8_t, kMaxDistSyms> dist_lens{};
            dist_lens.fill(5U);
            if (!lit_tab.Build(lit_lens) || !dist_tab.Build(dist_lens)) {
                return MakeError(ErrorCode::ParseError, "Failed to build fixed Huffman tables");
            }
        } else {
            std::uint32_t hlit_raw = 0U;
            std::uint32_t hdist_raw = 0U;
            std::uint32_t hclen_raw = 0U;
            if (!br.ReadBits(5U, hlit_raw) || !br.ReadBits(5U, hdist_raw) ||
                !br.ReadBits(4U, hclen_raw)) {
                return MakeError(ErrorCode::ParseError, "Truncated dynamic Huffman header");
            }
            const std::size_t nlit = hlit_raw + 257U;
            const std::size_t ndist = hdist_raw + 1U;
            const std::size_t ncode = hclen_raw + 4U;
            if (nlit > 286U || ndist > 30U) {
                return MakeError(ErrorCode::ParseError, "Invalid dynamic Huffman table counts");
            }
            std::array<std::uint8_t, 19> clens{};
            for (std::size_t i = 0U; i < ncode; ++i) {
                std::uint32_t v = 0U;
                if (!br.ReadBits(3U, v)) {
                    return MakeError(ErrorCode::ParseError, "Truncated code-length alphabet");
                }
                clens[kCodeOrder[i]] = static_cast<std::uint8_t>(v);
            }
            HuffmanTable cl_tab;
            if (!cl_tab.Build(clens)) {
                return MakeError(ErrorCode::ParseError, "Invalid code-length Huffman tree");
            }
            std::array<std::uint8_t, kMaxLitSyms + kMaxDistSyms> all_lens{};
            std::size_t idx = 0U;
            while (idx < nlit + ndist) {
                std::uint16_t sym = 0U;
                if (!cl_tab.Decode(br, sym)) {
                    return MakeError(ErrorCode::ParseError, "Invalid code-length symbol");
                }
                if (sym < 16U) {
                    all_lens[idx++] = static_cast<std::uint8_t>(sym);
                } else {
                    std::uint8_t rep_val = 0U;
                    std::uint32_t rep_len = 0U;
                    std::uint32_t extra = 0U;
                    if (sym == 16U) {
                        if (idx == 0U || !br.ReadBits(2U, extra)) {
                            return MakeError(ErrorCode::ParseError, "Invalid RLE-16 in Huffman");
                        }
                        rep_val = all_lens[idx - 1U];
                        rep_len = 3U + extra;
                    } else if (sym == 17U) {
                        if (!br.ReadBits(3U, extra)) {
                            return MakeError(ErrorCode::ParseError, "Truncated RLE-17 in Huffman");
                        }
                        rep_len = 3U + extra;
                    } else {
                        if (!br.ReadBits(7U, extra)) {
                            return MakeError(ErrorCode::ParseError, "Truncated RLE-18 in Huffman");
                        }
                        rep_len = 11U + extra;
                    }
                    if (idx + rep_len > nlit + ndist) {
                        return MakeError(ErrorCode::ParseError, "Huffman code-length overflow");
                    }
                    for (std::uint32_t r = 0U; r < rep_len; ++r) {
                        all_lens[idx++] = rep_val;
                    }
                }
            }
            if (all_lens[256] == 0U) {
                return MakeError(ErrorCode::ParseError, "Missing end-of-block symbol");
            }
            if (!lit_tab.Build(std::span<const std::uint8_t>(all_lens).subspan(0U, nlit)) ||
                !dist_tab.Build(std::span<const std::uint8_t>(all_lens).subspan(nlit, ndist))) {
                return MakeError(ErrorCode::ParseError, "Invalid dynamic Huffman tree");
            }
        }

        while (true) {
            std::uint16_t sym = 0U;
            if (!lit_tab.Decode(br, sym)) {
                return MakeError(ErrorCode::ParseError, "Truncated deflate literal/length stream");
            }
            if (sym < 256U) {
                if (out.size() >= max_output_bytes) {
                    return MakeError(ErrorCode::InvalidArgument, "Inflated output exceeds limit");
                }
                out.push_back(static_cast<std::byte>(sym));
            } else if (sym == 256U) {
                break;
            } else {
                const std::size_t lidx = sym - 257U;
                if (lidx >= kLenBase.size()) {
                    return MakeError(ErrorCode::ParseError, "Invalid deflate length code");
                }
                std::uint32_t lextra = 0U;
                if (!br.ReadBits(kLenExtra[lidx], lextra)) {
                    return MakeError(ErrorCode::ParseError, "Truncated deflate length extra bits");
                }
                const std::size_t length = kLenBase[lidx] + lextra;

                std::uint16_t dsym = 0U;
                if (!dist_tab.Decode(br, dsym) || dsym >= kDistBase.size()) {
                    return MakeError(ErrorCode::ParseError, "Invalid deflate distance code");
                }
                std::uint32_t dextra = 0U;
                if (!br.ReadBits(kDistExtra[dsym], dextra)) {
                    return MakeError(ErrorCode::ParseError, "Truncated deflate distance extra bits");
                }
                const std::size_t dist = kDistBase[dsym] + dextra;
                if (dist == 0U || dist > out.size()) {
                    return MakeError(ErrorCode::ParseError, "Deflate back-reference out of range");
                }
                if (length > max_output_bytes || out.size() > max_output_bytes - length) {
                    return MakeError(ErrorCode::InvalidArgument, "Inflated output exceeds limit");
                }
                for (std::size_t i = 0U; i < length; ++i) {
                    const std::byte b = out[out.size() - dist];
                    out.push_back(b);
                }
            }
        }
    } while (bfinal == 0U);
    return {};
}

[[nodiscard]] std::uint32_t ComputeAdler32(std::span<const std::byte> data) noexcept {
    constexpr std::uint32_t kMod = 65521U;
    std::uint32_t a = 1U;
    std::uint32_t b = 0U;
    for (std::byte v : data) {
        a = (a + std::to_integer<std::uint8_t>(v)) % kMod;
        b = (b + a) % kMod;
    }
    return (b << 16U) | a;
}

[[nodiscard]] std::uint32_t ComputeIeeeCrc32(std::span<const std::byte> data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::byte v : data) {
        crc ^= std::to_integer<std::uint8_t>(v);
        for (int i = 0; i < 8; ++i) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

[[nodiscard]] std::uint32_t ReadBe32(std::span<const std::byte> p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] std::uint32_t ReadLe32(std::span<const std::byte> p) noexcept {
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 8U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3])) << 24U);
}

} // namespace

Result<std::vector<std::byte>> InflateRaw(std::span<const std::byte> input,
                                          std::size_t max_output_bytes) {
    BitReader br{input};
    std::vector<std::byte> out;
    if (auto res = InflateBlocks(br, out, max_output_bytes); !res) {
        return std::unexpected(res.error());
    }
    return out;
}

Result<std::vector<std::byte>> InflateZlib(std::span<const std::byte> input,
                                           std::size_t max_output_bytes) {
    if (input.size() < 6U) {
        return MakeError(ErrorCode::ParseError, "Truncated zlib stream");
    }
    const std::uint8_t cmf = std::to_integer<std::uint8_t>(input[0]);
    const std::uint8_t flg = std::to_integer<std::uint8_t>(input[1]);
    if ((cmf & 0x0FU) != 8U || ((static_cast<unsigned>(cmf) * 256U + flg) % 31U) != 0U) {
        return MakeError(ErrorCode::ParseError, "Invalid zlib header");
    }
    if ((flg & 0x20U) != 0U) {
        return MakeError(ErrorCode::InvalidArgument, "Unsupported zlib preset dictionary");
    }
    BitReader br{input.subspan(2U, input.size() - 6U)};
    std::vector<std::byte> out;
    if (auto res = InflateBlocks(br, out, max_output_bytes); !res) {
        return std::unexpected(res.error());
    }
    const std::uint32_t expected_adler = ReadBe32(input.subspan(input.size() - 4U, 4U));
    if (ComputeAdler32(out) != expected_adler) {
        return MakeError(ErrorCode::ParseError, "Zlib Adler-32 mismatch");
    }
    return out;
}

Result<std::vector<std::byte>> InflateGzip(std::span<const std::byte> input,
                                           std::size_t max_output_bytes) {
    if (input.size() < 18U) {
        return MakeError(ErrorCode::ParseError, "Truncated gzip stream");
    }
    if (std::to_integer<std::uint8_t>(input[0]) != 0x1FU ||
        std::to_integer<std::uint8_t>(input[1]) != 0x8BU ||
        std::to_integer<std::uint8_t>(input[2]) != 0x08U) {
        return MakeError(ErrorCode::ParseError, "Invalid gzip magic/method");
    }
    const std::uint8_t flg = std::to_integer<std::uint8_t>(input[3]);
    std::size_t pos = 10U;
    if ((flg & 0x04U) != 0U) {
        if (pos + 2U > input.size() - 8U) {
            return MakeError(ErrorCode::ParseError, "Truncated gzip FEXTRA");
        }
        const std::uint16_t xlen = static_cast<std::uint16_t>(
            std::to_integer<std::uint8_t>(input[pos]) |
            (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[pos + 1U])) << 8U));
        pos += 2U;
        if (xlen > input.size() - 8U - pos) {
            return MakeError(ErrorCode::ParseError, "Truncated gzip FEXTRA payload");
        }
        pos += xlen;
    }
    if ((flg & 0x08U) != 0U) {
        while (pos < input.size() - 8U && std::to_integer<std::uint8_t>(input[pos]) != 0U) {
            ++pos;
        }
        if (pos >= input.size() - 8U) {
            return MakeError(ErrorCode::ParseError, "Unterminated gzip FNAME");
        }
        ++pos;
    }
    if ((flg & 0x10U) != 0U) {
        while (pos < input.size() - 8U && std::to_integer<std::uint8_t>(input[pos]) != 0U) {
            ++pos;
        }
        if (pos >= input.size() - 8U) {
            return MakeError(ErrorCode::ParseError, "Unterminated gzip FCOMMENT");
        }
        ++pos;
    }
    if ((flg & 0x02U) != 0U) {
        if (pos + 2U > input.size() - 8U) {
            return MakeError(ErrorCode::ParseError, "Truncated gzip FHCRC");
        }
        pos += 2U;
    }

    if (pos > input.size() - 8U) {
        return MakeError(ErrorCode::ParseError, "Truncated gzip payload");
    }
    BitReader br{input.subspan(pos, input.size() - 8U - pos)};
    std::vector<std::byte> out;
    if (auto res = InflateBlocks(br, out, max_output_bytes); !res) {
        return std::unexpected(res.error());
    }
    const auto trailer = input.subspan(input.size() - 8U, 8U);
    const std::uint32_t expected_crc = ReadLe32(trailer.subspan(0U, 4U));
    const std::uint32_t expected_isize = ReadLe32(trailer.subspan(4U, 4U));
    if (ComputeIeeeCrc32(out) != expected_crc ||
        static_cast<std::uint32_t>(out.size() & 0xFFFFFFFFU) != expected_isize) {
        return MakeError(ErrorCode::ParseError, "Gzip CRC32/ISIZE mismatch");
    }
    return out;
}

} // namespace harbour
