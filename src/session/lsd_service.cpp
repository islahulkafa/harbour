#include "session/lsd_service.hpp"

#include <array>

#include "core/rust_ffi.hpp"
#include "crypto/random.hpp"

namespace harbour {

namespace {

constexpr IpAddress::V4Bytes kLsdMulticastV4{239, 192, 152, 143};
constexpr IpAddress::V6Bytes kLsdMulticastV6{0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                             0x00, 0x00, 0x00, 0x00, 0xEF, 0xC0, 0x98, 0x8F};
constexpr std::uint16_t kLsdPort = 6771U;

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
    static_assert(sizeof(InfoHash) == 20U);
    ffi::ScopedFfiBytes out;
    const auto* hash_bytes = reinterpret_cast<const std::uint8_t (*)[20]>(hashes.data());
    const auto status = harbour_rs_lsd_encode(listen_port, hash_bytes, hashes.size(),
                                               ffi::FfiByteView(cookie), ipv6, &out.raw);
    if (status != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

std::vector<std::pair<InfoHash, Endpoint>>
LsdService::ParseAnnouncePacket(std::span<const std::byte> data, const IpAddress& source_ip,
                                std::string_view local_cookie) {
    std::uint16_t port{};
    ffi::ScopedFfiBytes hashes;
    const auto status = harbour_rs_lsd_parse(ffi::FfiByteView(data), ffi::FfiByteView(local_cookie),
                                              &port, &hashes.raw);
    if (status != HARBOUR_FFI_OK) {
        return {};
    }
    const auto parsed = ffi::FfiFlatHashes<InfoHash>(hashes.raw);
    std::vector<std::pair<InfoHash, Endpoint>> out;
    out.reserve(parsed.size());
    for (const auto& hash : parsed) {
        out.emplace_back(hash, Endpoint{source_ip, port});
    }
    return out;
}

} // namespace harbour
