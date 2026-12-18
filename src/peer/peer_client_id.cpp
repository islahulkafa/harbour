#include "peer/peer_client_id.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <utility>

namespace harbour {

namespace {

[[nodiscard]] std::string SanitizeClientString(std::string_view raw) {
    std::string out;
    out.reserve(std::min<std::size_t>(raw.size(), 64U));
    bool prev_space = true;
    for (unsigned char c : raw) {
        if (c < 0x20U || c == 0x7FU) {
            continue;
        }
        if (std::isspace(c) != 0) {
            if (!prev_space && out.size() < 64U) {
                out.push_back(' ');
                prev_space = true;
            }
            continue;
        }
        if (out.size() >= 64U) {
            break;
        }
        out.push_back(static_cast<char>(c));
        prev_space = false;
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] std::optional<std::uint32_t> Base62Digit(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
        return static_cast<std::uint32_t>(ch - '0');
    }
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<std::uint32_t>(10 + (ch - 'A'));
    }
    if (ch >= 'a' && ch <= 'z') {
        return static_cast<std::uint32_t>(36 + (ch - 'a'));
    }
    return std::nullopt;
}

[[nodiscard]] std::string FormatAzureusVersion(std::string_view ver4) {
    if (ver4.size() != 4U) {
        return {};
    }
    std::array<std::uint32_t, 4> nums{};
    std::size_t count = 0U;
    for (std::size_t i = 0; i < 4U; ++i) {
        const auto d = Base62Digit(ver4[i]);
        if (!d.has_value()) {
            break;
        }
        nums[count++] = *d;
    }
    if (count == 0U) {
        return {};
    }
    if (count == 4U && nums[3] == 0U) {
        count = 3U;
    }
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0U) {
            out.push_back('.');
        }
        out += std::to_string(nums[i]);
    }
    return out;
}

[[nodiscard]] std::string_view LookupAzureusClient(std::string_view code) noexcept {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 25> kClients{{
        {"qB", "qBittorrent"}, {"TR", "Transmission"}, {"DE", "Deluge"},
        {"UT", "uTorrent"},    {"UM", "uTorrent Mac"}, {"UE", "uTorrent Web"},
        {"BT", "BitTorrent"},  {"LT", "libtorrent"},   {"lt", "rTorrent"},
        {"HB", "Harbour"},     {"BC", "BitComet"},     {"AZ", "BiglyBT"},
        {"KT", "KTorrent"},    {"AR", "Aria2"},        {"FD", "Free Download Manager"},
        {"PI", "PicoTorrent"}, {"TI", "Tixati"},       {"WW", "WebTorrent"},
        {"XL", "Xunlei"},      {"XF", "Xfplay"},       {"WT", "BitLet"},
        {"PB", "PB"},          {"SD", "Thunder"},      {"HL", "Halite"},
        {"KG", "KGet"},
    }};
    for (const auto& [k, name] : kClients) {
        if (k == code) {
            return name;
        }
    }
    return {};
}

[[nodiscard]] std::string_view LookupShadowClient(char code) noexcept {
    switch (code) {
    case 'S':
        return "Shadow's";
    case 'T':
        return "BitTornado";
    case 'U':
        return "UPnP NAT BitTorrent";
    case 'A':
        return "ABC";
    case 'O':
        return "Osprey Permaseed";
    default:
        return {};
    }
}

} // namespace

std::string DecodePeerClientName(std::span<const std::byte, 20> peer_id,
                                 std::string_view ext_client_version) {
    if (!ext_client_version.empty()) {
        std::string clean = SanitizeClientString(ext_client_version);
        if (!clean.empty()) {
            return clean;
        }
    }

    std::string raw(20U, '\0');
    for (std::size_t i = 0; i < 20U; ++i) {
        raw[i] = static_cast<char>(std::to_integer<unsigned char>(peer_id[i]));
    }

    if (raw[0] == '-' && raw[7] == '-') {
        const std::string_view code(raw.data() + 1, 2U);
        const std::string_view ver4(raw.data() + 3, 4U);
        const std::string_view known = LookupAzureusClient(code);
        const std::string ver = FormatAzureusVersion(ver4);
        if (!known.empty()) {
            return ver.empty() ? std::string(known) : (std::string(known) + " " + ver);
        }
        const std::string fallback = SanitizeClientString(std::string_view(raw.data() + 1, 6U));
        return fallback.empty() ? std::string("Unknown") : fallback;
    }

    if (raw[0] == 'M' && raw[2] == '-' && raw[4] == '-' && raw[6] == '-' && raw[7] == '-' &&
        std::isdigit(static_cast<unsigned char>(raw[1])) != 0 &&
        std::isdigit(static_cast<unsigned char>(raw[3])) != 0 &&
        std::isdigit(static_cast<unsigned char>(raw[5])) != 0) {
        return std::string("Mainline ") + raw[1] + "." + raw[3] + "." + raw[5];
    }

    if (const std::string_view shadow = LookupShadowClient(raw[0]);
        !shadow.empty() && raw[4] == '-' && raw[5] == '-' && raw[6] == '-') {
        const auto d0 = Base62Digit(raw[1]);
        const auto d1 = Base62Digit(raw[2]);
        const auto d2 = Base62Digit(raw[3]);
        if (d0 && d1 && d2) {
            return std::string(shadow) + " " + std::to_string(*d0) + "." + std::to_string(*d1) +
                   "." + std::to_string(*d2);
        }
    }

    return "Unknown";
}

} // namespace harbour
