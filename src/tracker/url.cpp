#include "tracker/url.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>

namespace harbour {

namespace {

[[nodiscard]] bool IsUnreserved(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == '.' || c == '~';
}

[[nodiscard]] std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

} // namespace

Result<ParsedUrl> ParseUrl(std::string_view url) {
    const std::size_t scheme_pos = url.find("://");
    if (scheme_pos == std::string_view::npos || scheme_pos == 0U) {
        return MakeError(ErrorCode::ParseError, "URL missing scheme");
    }

    ParsedUrl parsed;
    parsed.scheme = ToLowerAscii(url.substr(0, scheme_pos));
    std::string_view rest = url.substr(scheme_pos + 3U);

    const std::size_t slash_pos = rest.find('/');
    const std::string_view authority =
        slash_pos == std::string_view::npos ? rest : rest.substr(0, slash_pos);
    parsed.path_and_query =
        slash_pos == std::string_view::npos ? "/" : std::string(rest.substr(slash_pos));

    if (authority.empty()) {
        return MakeError(ErrorCode::ParseError, "URL missing authority");
    }

    // Strip optional userinfo@
    const std::size_t at_pos = authority.rfind('@');
    const std::string_view hostport =
        at_pos == std::string_view::npos ? authority : authority.substr(at_pos + 1U);

    std::string_view port_sv;
    if (hostport.front() == '[') {
        const std::size_t close_bracket = hostport.find(']');
        if (close_bracket == std::string_view::npos) {
            return MakeError(ErrorCode::ParseError, "Malformed IPv6 host in URL");
        }
        parsed.host = std::string(hostport.substr(1U, close_bracket - 1U));
        if (close_bracket + 1U < hostport.size()) {
            if (hostport[close_bracket + 1U] != ':') {
                return MakeError(ErrorCode::ParseError, "Invalid port delimiter after IPv6 host");
            }
            port_sv = hostport.substr(close_bracket + 2U);
        }
    } else {
        const std::size_t colon = hostport.rfind(':');
        if (colon != std::string_view::npos) {
            parsed.host = std::string(hostport.substr(0, colon));
            port_sv = hostport.substr(colon + 1U);
        } else {
            parsed.host = std::string(hostport);
        }
    }

    if (parsed.host.empty()) {
        return MakeError(ErrorCode::ParseError, "URL host is empty");
    }

    if (!port_sv.empty()) {
        std::uint16_t port = 0;
        const auto [ptr, ec] =
            std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), port);
        if (ec != std::errc{} || ptr != port_sv.data() + port_sv.size() || port == 0U) {
            return MakeError(ErrorCode::ParseError, "Invalid port in URL");
        }
        parsed.port = port;
    } else if (parsed.scheme == "http") {
        parsed.port = 80U;
    } else if (parsed.scheme == "https") {
        parsed.port = 443U;
    } else if (parsed.scheme == "udp") {
        parsed.port = 6969U;
    } else {
        return MakeError(ErrorCode::ParseError, "Unsupported URL scheme without port");
    }

    return parsed;
}

std::string ResolveUrlReference(std::string_view base, std::string_view reference) {
    reference = reference.substr(0, reference.find('#'));
    base = base.substr(0, base.find_first_of("?#"));
    const auto scheme_end = reference.find(':');
    if (scheme_end != reference.npos && scheme_end < reference.find_first_of("/?"))
        return std::string(reference);
    const auto authority = base.find("://");
    if (authority == base.npos)
        return std::string(reference);
    if (reference.starts_with("//"))
        return std::string(base.substr(0, authority + 1)) + std::string(reference);
    const auto path = base.find('/', authority + 3);
    const auto origin = base.substr(0, path);
    if (reference.starts_with('/'))
        return std::string(origin) + std::string(reference);
    if (reference.empty() || reference.starts_with('?'))
        return std::string(base) + (path == base.npos ? "/" : "") + std::string(reference);
    const auto directory = path == base.npos ? base : base.substr(0, base.rfind('/'));
    return std::string(directory) + '/' + std::string(reference);
}

std::string PercentEncodeBytes(std::span<const std::byte> bytes) {
    std::string out;
    out.reserve(bytes.size() * 3U);
    for (std::byte b : bytes) {
        const auto ch = std::to_integer<unsigned char>(b);
        if (IsUnreserved(ch)) {
            out.push_back(static_cast<char>(ch));
        } else {
            out += std::format("%{:02x}", static_cast<unsigned int>(ch));
        }
    }
    return out;
}

std::string PercentEncodeString(std::string_view text) {
    return PercentEncodeBytes(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

} // namespace harbour
