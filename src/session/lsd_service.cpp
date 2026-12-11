#include "session/lsd_service.hpp"

#include <array>
#include <cctype>
#include <charconv>
#include <format>

#include "crypto/random.hpp"

namespace harbour {

namespace {

constexpr IpAddress::V4Bytes kLsdMulticastV4{239, 192, 152, 143};
constexpr IpAddress::V6Bytes kLsdMulticastV6{0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                             0x00, 0x00, 0x00, 0x00, 0xEF, 0xC0, 0x98, 0x8F};
constexpr std::uint16_t kLsdPort = 6771U;

[[nodiscard]] std::optional<InfoHash> ParseHex40(std::string_view hex) noexcept {
    if (hex.size() != 40U)
        return std::nullopt;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return 10 + c - 'a';
        if (c >= 'A' && c <= 'F')
            return 10 + c - 'A';
        return -1;
    };
    InfoHash out{};
    for (std::size_t i = 0; i < 20U; ++i) {
        const int hi = nib(hex[i * 2U]);
        const int lo = nib(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0)
            return std::nullopt;
        out[i] = static_cast<std::byte>((hi << 4) | lo);
    }
    return out;
}

} // namespace

LsdService::LsdService(NativeSocket socket, NativeSocket socket_v6, std::string cookie)
    : socket_(std::move(socket)), socket_v6_(std::move(socket_v6)), cookie_(std::move(cookie)) {}

Result<std::unique_ptr<LsdService>> LsdService::Create() {
    auto sock = NativeSocket::CreateUdp(false);
    if (!sock) {
        return std::unexpected(sock.error());
    }
    (void)sock->SetNonBlocking(true);
    (void)sock->SetReuseAddr(true);
    if (auto b = sock->Bind(Endpoint{IpAddress::AnyV4(), kLsdPort}); !b) {
        if (auto b2 = sock->Bind(Endpoint{IpAddress::AnyV4(), 0}); !b2) {
            return std::unexpected(b2.error());
        }
    }
    (void)sock->JoinMulticastV4(IpAddress(kLsdMulticastV4));

    NativeSocket sock6;
    if (auto s6 = NativeSocket::CreateUdp(true); s6.has_value()) {
        (void)s6->SetIpv6Only(true);
        (void)s6->SetNonBlocking(true);
        (void)s6->SetReuseAddr(true);
        if (s6->Bind(Endpoint{IpAddress::AnyV6(), kLsdPort}).has_value() ||
            s6->Bind(Endpoint{IpAddress::AnyV6(), 0}).has_value()) {
            if (s6->JoinMulticastV6(IpAddress(kLsdMulticastV6)).has_value()) {
                sock6 = std::move(*s6);
            }
        }
    }

    std::array<std::byte, 8> rnd{};
    (void)FillRandomBytes(rnd);
    return std::unique_ptr<LsdService>(
        new LsdService(std::move(*sock), std::move(sock6), ToHex(rnd)));
}

void LsdService::Announce(std::uint16_t listen_port, std::span<const InfoHash> public_hashes) {
    if (public_hashes.empty() || listen_port == 0U) {
        return;
    }
    const auto pkt = BuildAnnouncePacket(listen_port, public_hashes, cookie_, false);
    (void)socket_.SendTo(pkt, Endpoint{IpAddress(kLsdMulticastV4), kLsdPort});
    if (socket_v6_.IsValid()) {
        const auto pkt6 = BuildAnnouncePacket(listen_port, public_hashes, cookie_, true);
        (void)socket_v6_.SendTo(pkt6, Endpoint{IpAddress(kLsdMulticastV6), kLsdPort});
    }
}

std::vector<std::pair<InfoHash, Endpoint>> LsdService::OnReadable() {
    std::vector<std::pair<InfoHash, Endpoint>> discovered;
    std::array<std::byte, 2048> buf{};
    auto drain = [&](NativeSocket& s) {
        if (!s.IsValid()) {
            return;
        }
        while (true) {
            auto rec = s.RecvFrom(buf);
            if (!rec || !rec->has_value()) {
                break;
            }
            auto parsed = ParseAnnouncePacket(std::span<const std::byte>(buf.data(), (*rec)->first),
                                              (*rec)->second.ip, cookie_);
            discovered.insert(discovered.end(), parsed.begin(), parsed.end());
        }
    };
    drain(socket_);
    drain(socket_v6_);
    return discovered;
}

std::vector<std::byte> LsdService::BuildAnnouncePacket(std::uint16_t listen_port,
                                                       std::span<const InfoHash> hashes,
                                                       std::string_view cookie, bool ipv6) {
    const std::string_view host = ipv6 ? "[ff15::efc0:988f]:6771" : "239.192.152.143:6771";
    std::string msg = std::format("BT-SEARCH * HTTP/1.1\r\n"
                                  "Host: {}\r\n"
                                  "Port: {}\r\n",
                                  host, listen_port);
    for (const auto& h : hashes) {
        msg += std::format("Infohash: {}\r\n", ToHex(h));
    }
    if (!cookie.empty()) {
        msg += std::format("cookie: {}\r\n", cookie);
    }
    msg += "\r\n\r\n";
    const auto* p = reinterpret_cast<const std::byte*>(msg.data());
    return {p, p + msg.size()};
}

std::vector<std::pair<InfoHash, Endpoint>>
LsdService::ParseAnnouncePacket(std::span<const std::byte> data, const IpAddress& source_ip,
                                std::string_view local_cookie) {
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    if (!text.starts_with("BT-SEARCH * HTTP/1.1")) {
        return {};
    }

    std::uint16_t port = 0;
    std::string_view cookie;
    std::vector<InfoHash> hashes;

    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t eol = text.find("\r\n", pos);
        const std::string_view line =
            eol == std::string_view::npos ? text.substr(pos) : text.substr(pos, eol - pos);
        pos = eol == std::string_view::npos ? text.size() : eol + 2U;

        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos)
            continue;
        std::string key(line.substr(0, colon));
        for (char& c : key) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        std::string_view val = line.substr(colon + 1U);
        while (!val.empty() && val.front() == ' ')
            val.remove_prefix(1U);

        if (key == "port") {
            (void)std::from_chars(val.data(), val.data() + val.size(), port);
        } else if (key == "cookie") {
            cookie = val;
        } else if (key == "infohash") {
            if (auto h = ParseHex40(val); h.has_value()) {
                hashes.push_back(*h);
            }
        }
    }

    if (!local_cookie.empty() && cookie == local_cookie) {
        return {};
    }
    if (port == 0U || hashes.empty()) {
        return {};
    }

    std::vector<std::pair<InfoHash, Endpoint>> out;
    out.reserve(hashes.size());
    for (const auto& h : hashes) {
        out.emplace_back(h, Endpoint{source_ip, port});
    }
    return out;
}

} // namespace harbour
