#include "torrent/magnet_uri.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace harbour {

namespace {

[[nodiscard]] std::optional<std::uint8_t> HexNibble(char c) noexcept {
    if (c >= '0' && c <= '9')
        return static_cast<std::uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f')
        return static_cast<std::uint8_t>(10 + c - 'a');
    if (c >= 'A' && c <= 'F')
        return static_cast<std::uint8_t>(10 + c - 'A');
    return std::nullopt;
}

[[nodiscard]] std::string UrlDecode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2U < input.size()) {
            const auto hi = HexNibble(input[i + 1U]);
            const auto lo = HexNibble(input[i + 2U]);
            if (hi && lo) {
                out.push_back(static_cast<char>((*hi << 4U) | *lo));
                i += 2U;
                continue;
            }
        }
        if (input[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

[[nodiscard]] std::string UrlEncode(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2U);
    for (unsigned char c : input) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
                                c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4U) & 0x0FU]);
            out.push_back(kHex[c & 0x0FU]);
        }
    }
    return out;
}

[[nodiscard]] Result<InfoHash> DecodeHexInfoHash(std::string_view hex) {
    if (hex.size() != 40U) {
        return MakeError(ErrorCode::ParseError, "Invalid hex info_hash length");
    }
    InfoHash hash{};
    for (std::size_t i = 0; i < 20U; ++i) {
        const auto hi = HexNibble(hex[i * 2U]);
        const auto lo = HexNibble(hex[i * 2U + 1U]);
        if (!hi || !lo) {
            return MakeError(ErrorCode::ParseError, "Invalid hex digit in info_hash");
        }
        hash[i] = static_cast<std::byte>((*hi << 4U) | *lo);
    }
    return hash;
}

[[nodiscard]] Result<Sha256Hash> DecodeHexSha256(std::string_view hex) {
    if (hex.size() != 64U) {
        return MakeError(ErrorCode::ParseError, "Invalid SHA-256 hex length");
    }
    Sha256Hash hash{};
    for (std::size_t i = 0; i < 32U; ++i) {
        const auto hi = HexNibble(hex[i * 2U]);
        const auto lo = HexNibble(hex[i * 2U + 1U]);
        if (!hi || !lo) {
            return MakeError(ErrorCode::ParseError, "Invalid hex digit in btmh");
        }
        hash[i] = static_cast<std::byte>((*hi << 4U) | *lo);
    }
    return hash;
}

[[nodiscard]] Result<InfoHash> DecodeBase32InfoHash(std::string_view b32) {
    if (b32.size() != 32U) {
        return MakeError(ErrorCode::ParseError, "Invalid Base32 info_hash length");
    }
    InfoHash hash{};
    std::uint32_t buffer = 0;
    int bits_left = 0;
    std::size_t out_idx = 0;

    for (char raw : b32) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
        std::uint32_t val = 0;
        if (c >= 'A' && c <= 'Z') {
            val = static_cast<std::uint32_t>(c - 'A');
        } else if (c >= '2' && c <= '7') {
            val = static_cast<std::uint32_t>(26 + c - '2');
        } else {
            return MakeError(ErrorCode::ParseError, "Invalid Base32 character in info_hash");
        }

        buffer = (buffer << 5U) | val;
        bits_left += 5;
        if (bits_left >= 8) {
            bits_left -= 8;
            hash[out_idx++] = static_cast<std::byte>((buffer >> bits_left) & 0xFFU);
        }
    }
    if (out_idx != 20U) {
        return MakeError(ErrorCode::ParseError, "Decoded Base32 info_hash length mismatch");
    }
    return hash;
}

} // namespace

Result<MagnetUri> ParseMagnetUri(std::string_view uri) {
    constexpr std::string_view kPrefix = "magnet:?";
    if (!uri.starts_with(kPrefix)) {
        return MakeError(ErrorCode::ParseError, "URI does not start with magnet:?");
    }

    MagnetUri result;
    bool has_xt = false;
    std::string_view query = uri.substr(kPrefix.size());

    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = amp == std::string_view::npos ? query : query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1U);

        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string_view val = pair.substr(eq + 1U);

        if (key == "xt") {
            const std::string decoded = UrlDecode(val);
            constexpr std::string_view kBtih = "urn:btih:";
            constexpr std::string_view kBtmh = "urn:btmh:1220";
            if (std::string_view(decoded).starts_with(kBtih)) {
                const std::string_view hash_part = std::string_view(decoded).substr(kBtih.size());
                Result<InfoHash> parsed_hash = MakeError(ErrorCode::ParseError, "Unsupported btih");
                if (hash_part.size() == 40U) {
                    parsed_hash = DecodeHexInfoHash(hash_part);
                } else if (hash_part.size() == 32U) {
                    parsed_hash = DecodeBase32InfoHash(hash_part);
                }
                if (!parsed_hash) {
                    return std::unexpected(parsed_hash.error());
                }
                result.info_hash_v1 = *parsed_hash;
                has_xt = true;
            } else if (std::string_view(decoded).starts_with(kBtmh)) {
                const std::string_view hash_part = std::string_view(decoded).substr(kBtmh.size());
                auto parsed_v2 = DecodeHexSha256(hash_part);
                if (!parsed_v2) {
                    return std::unexpected(parsed_v2.error());
                }
                result.info_hash_v2 = *parsed_v2;
                has_xt = true;
            }
        } else if (key == "dn") {
            result.display_name = UrlDecode(val);
        } else if (key == "tr") {
            std::string tr = UrlDecode(val);
            if (!tr.empty()) {
                result.trackers.push_back(std::move(tr));
            }
        } else if (key == "x.pe") {
            std::string pe = UrlDecode(val);
            if (!pe.empty()) {
                result.peer_hints.push_back(std::move(pe));
            }
        } else if (key == "ws") {
            std::string ws = UrlDecode(val);
            if ((ws.starts_with("http://") || ws.starts_with("https://")) &&
                std::ranges::find(result.web_seeds, ws) == result.web_seeds.end()) {
                result.web_seeds.push_back(std::move(ws));
            }
        } else if (key == "so") {
            const std::string decoded = UrlDecode(val);
            std::size_t pos = 0U;
            while (pos < decoded.size() && result.select_only.size() < 4096U) {
                const std::size_t comma = decoded.find(',', pos);
                const std::string_view tok =
                    comma == std::string::npos ? std::string_view(decoded).substr(pos)
                                               : std::string_view(decoded).substr(pos, comma - pos);
                if (!tok.empty()) {
                    const std::size_t dash = tok.find('-');
                    auto parse_idx = [](std::string_view s) -> std::optional<std::size_t> {
                        if (s.empty()) {
                            return std::nullopt;
                        }
                        std::size_t v = 0U;
                        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
                        if (ec != std::errc{} || ptr != s.data() + s.size()) {
                            return std::nullopt;
                        }
                        return v;
                    };
                    if (dash == std::string_view::npos) {
                        if (auto idx = parse_idx(tok)) {
                            result.select_only.push_back(MagnetFileRange{*idx, *idx});
                        }
                    } else {
                        const auto a = parse_idx(tok.substr(0, dash));
                        const auto b = parse_idx(tok.substr(dash + 1U));
                        if (a && b && *a <= *b) {
                            result.select_only.push_back(MagnetFileRange{*a, *b});
                        }
                    }
                }
                if (comma == std::string::npos) {
                    break;
                }
                pos = comma + 1U;
            }
        }
    }

    if (!result.select_only.empty()) {
        std::ranges::sort(result.select_only,
                          [](const MagnetFileRange& a, const MagnetFileRange& b) {
                              return a.first < b.first || (a.first == b.first && a.last < b.last);
                          });
        std::vector<MagnetFileRange> merged;
        merged.reserve(result.select_only.size());
        for (const auto& r : result.select_only) {
            if (!merged.empty() && r.first <= merged.back().last + 1U) {
                merged.back().last = std::max(merged.back().last, r.last);
            } else {
                merged.push_back(r);
            }
        }
        result.select_only = std::move(merged);
    }

    if (!has_xt) {
        return MakeError(ErrorCode::ParseError,
                         "Magnet URI missing valid xt=urn:btih or xt=urn:btmh");
    }
    result.info_hash = result.info_hash_v1.has_value() ? *result.info_hash_v1
                                                       : TruncateV2InfoHash(*result.info_hash_v2);
    return result;
}

bool IsFileSelectedByMagnet(std::size_t file_index,
                            std::span<const MagnetFileRange> ranges) noexcept {
    if (ranges.empty()) {
        return true;
    }
    for (const auto& r : ranges) {
        if (file_index >= r.first && file_index <= r.last) {
            return true;
        }
    }
    return false;
}

std::vector<FilePriority> BuildFilePrioritiesFromMagnet(const TorrentMeta& meta,
                                                        std::span<const MagnetFileRange> ranges) {
    std::vector<FilePriority> priorities(meta.files.size(), FilePriority::Skip);
    for (std::size_t i = 0; i < meta.files.size(); ++i) {
        if (meta.files[i].is_pad) {
            continue;
        }
        if (IsFileSelectedByMagnet(i, ranges)) {
            priorities[i] = FilePriority::Normal;
        }
    }
    return priorities;
}

std::vector<MagnetFileRange>
ComputeMagnetSelectOnlyRanges(const TorrentMeta& meta, std::span<const FilePriority> priorities) {
    if (meta.files.empty() || priorities.size() != meta.files.size()) {
        return {};
    }
    bool any_non_pad_skipped = false;
    std::vector<MagnetFileRange> ranges;
    for (std::size_t i = 0; i < meta.files.size(); ++i) {
        if (meta.files[i].is_pad) {
            continue;
        }
        if (priorities[i] == FilePriority::Skip) {
            any_non_pad_skipped = true;
            continue;
        }
        if (!ranges.empty() && ranges.back().last + 1U == i) {
            ranges.back().last = i;
        } else {
            ranges.push_back(MagnetFileRange{i, i});
        }
    }
    if (!any_non_pad_skipped) {
        return {};
    }
    return ranges;
}

std::string FormatMagnetUri(const InfoHash& info_hash, std::string_view display_name,
                            std::span<const std::string> trackers,
                            std::span<const MagnetFileRange> select_only) {
    return FormatMagnetUri(info_hash, std::nullopt, display_name, trackers, select_only);
}

std::string FormatMagnetUri(const std::optional<InfoHash>& v1_hash,
                            const std::optional<Sha256Hash>& v2_hash, std::string_view display_name,
                            std::span<const std::string> trackers,
                            std::span<const MagnetFileRange> select_only) {
    static constexpr char kLowerHex[] = "0123456789abcdef";
    auto append_hex = [&](std::string& dst, std::span<const std::byte> bytes) {
        for (std::byte b : bytes) {
            const auto v = static_cast<unsigned char>(b);
            dst.push_back(kLowerHex[(v >> 4U) & 0x0FU]);
            dst.push_back(kLowerHex[v & 0x0FU]);
        }
    };

    std::string out = "magnet:?";
    out.reserve(96U + display_name.size() * 2U);
    bool need_amp = false;
    if (v1_hash.has_value()) {
        out.append("xt=urn:btih:");
        append_hex(out, *v1_hash);
        need_amp = true;
    }
    if (v2_hash.has_value()) {
        if (need_amp) {
            out.push_back('&');
        }
        out.append("xt=urn:btmh:1220");
        append_hex(out, *v2_hash);
        need_amp = true;
    }
    if (!display_name.empty()) {
        if (need_amp) {
            out.push_back('&');
        }
        out.append("dn=");
        out.append(UrlEncode(display_name));
        need_amp = true;
    }
    for (const auto& tr : trackers) {
        if (!tr.empty()) {
            if (need_amp) {
                out.push_back('&');
            }
            out.append("tr=");
            out.append(UrlEncode(tr));
            need_amp = true;
        }
    }
    if (!select_only.empty()) {
        if (need_amp) {
            out.push_back('&');
        }
        out.append("so=");
        for (std::size_t i = 0; i < select_only.size(); ++i) {
            if (i > 0U) {
                out.push_back(',');
            }
            const auto& r = select_only[i];
            out.append(std::to_string(r.first));
            if (r.last > r.first) {
                out.push_back('-');
                out.append(std::to_string(r.last));
            }
        }
    }
    return out;
}

} // namespace harbour
