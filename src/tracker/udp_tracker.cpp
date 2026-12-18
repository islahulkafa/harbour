#include "tracker/udp_tracker.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <functional>

#include "crypto/random.hpp"
#include "net/socks5.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "tracker/http_client.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

constexpr std::uint64_t kUdpProtocolId = 0x41727101980ULL;

constexpr void WriteBe32(std::byte* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    p[1] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    p[2] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[3] = static_cast<std::byte>(v & 0xFFU);
}

constexpr void WriteBe64(std::byte* p, std::uint64_t v) noexcept {
    WriteBe32(p, static_cast<std::uint32_t>(v >> 32U));
    WriteBe32(p + 4, static_cast<std::uint32_t>(v & 0xFFFFFFFFU));
}

constexpr void WriteBe16(std::byte* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[1] = static_cast<std::byte>(v & 0xFFU);
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] constexpr std::uint64_t ReadBe64(const std::byte* p) noexcept {
    return (static_cast<std::uint64_t>(ReadBe32(p)) << 32ULL) | ReadBe32(p + 4);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[0])) << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[1])));
}

[[nodiscard]] std::uint32_t RandomTxId() noexcept {
    std::array<std::byte, 4> buf{};
    (void)FillRandomBytes(buf);
    return ReadBe32(buf.data());
}

[[nodiscard]] std::uint32_t UdpEventCode(TrackerEvent ev) noexcept {
    switch (ev) {
    case TrackerEvent::None:
        return 0U;
    case TrackerEvent::Completed:
        return 1U;
    case TrackerEvent::Started:
        return 2U;
    case TrackerEvent::Stopped:
        return 3U;
    }
    return 0U;
}

} // namespace

std::array<std::byte, 16>
UdpTrackerCodec::BuildConnectRequest(std::uint32_t transaction_id) noexcept {
    std::array<std::byte, 16> pkt{};
    WriteBe64(pkt.data(), kUdpProtocolId);
    WriteBe32(pkt.data() + 8, 0U);
    WriteBe32(pkt.data() + 12, transaction_id);
    return pkt;
}

Result<std::uint64_t> UdpTrackerCodec::ParseConnectResponse(std::span<const std::byte> data,
                                                            std::uint32_t expected_transaction_id) {
    if (data.size() < 16U) {
        return MakeError(ErrorCode::ParseError, "UDP tracker connect response too short");
    }
    const std::uint32_t action = ReadBe32(data.data());
    const std::uint32_t tx_id = ReadBe32(data.data() + 4);
    if (tx_id != expected_transaction_id) {
        return MakeError(ErrorCode::ProtocolError, "UDP tracker transaction_id mismatch");
    }
    if (action == 3U) {
        const std::string msg(reinterpret_cast<const char*>(data.data() + 8), data.size() - 8U);
        return MakeError(ErrorCode::ProtocolError, std::format("UDP tracker error: {}", msg));
    }
    if (action != 0U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid UDP tracker connect action");
    }
    return ReadBe64(data.data() + 8);
}

std::array<std::byte, 98>
UdpTrackerCodec::BuildAnnounceRequest(std::uint64_t connection_id, std::uint32_t transaction_id,
                                      const TrackerAnnounceRequest& req) noexcept {
    std::array<std::byte, 98> pkt{};
    WriteBe64(pkt.data(), connection_id);
    WriteBe32(pkt.data() + 8, 1U); // announce
    WriteBe32(pkt.data() + 12, transaction_id);
    std::memcpy(pkt.data() + 16, req.info_hash.data(), 20U);
    std::memcpy(pkt.data() + 36, req.peer_id.data(), 20U);
    WriteBe64(pkt.data() + 56, req.downloaded);
    WriteBe64(pkt.data() + 64, req.left);
    WriteBe64(pkt.data() + 72, req.uploaded);
    WriteBe32(pkt.data() + 80, UdpEventCode(req.event));
    WriteBe32(pkt.data() + 84, 0U);          // IP address 0 = default
    WriteBe32(pkt.data() + 88, 0x48425255U); // key
    WriteBe32(pkt.data() + 92, req.numwant);
    WriteBe16(pkt.data() + 96, req.port);
    return pkt;
}

Result<TrackerResponse>
UdpTrackerCodec::ParseAnnounceResponse(std::span<const std::byte> data,
                                       std::uint32_t expected_transaction_id, bool ipv6) {
    if (data.size() < 8U) {
        return MakeError(ErrorCode::ParseError, "UDP tracker response too short");
    }
    const std::uint32_t action = ReadBe32(data.data());
    const std::uint32_t tx_id = ReadBe32(data.data() + 4);
    if (tx_id != expected_transaction_id) {
        return MakeError(ErrorCode::ProtocolError, "UDP tracker announce transaction_id mismatch");
    }
    if (action == 3U) {
        const std::string msg(reinterpret_cast<const char*>(data.data() + 8), data.size() - 8U);
        return MakeError(ErrorCode::ProtocolError, std::format("UDP tracker error: {}", msg));
    }
    if (action != 1U || data.size() < 20U) {
        return MakeError(ErrorCode::ParseError, "Invalid UDP tracker announce response");
    }

    TrackerResponse resp;
    resp.interval_sec = std::max<std::uint32_t>(1U, ReadBe32(data.data() + 8));
    resp.leechers = ReadBe32(data.data() + 12);
    resp.seeders = ReadBe32(data.data() + 16);

    if (ipv6) {
        for (std::size_t off = 20U; off + 18U <= data.size(); off += 18U) {
            IpAddress::V6Bytes ip{};
            std::memcpy(ip.data(), data.data() + off, 16U);
            const std::uint16_t port = ReadBe16(data.data() + off + 16U);
            if (port != 0U) {
                resp.peers.push_back(Endpoint{IpAddress(ip), port});
            }
        }
    } else {
        for (std::size_t off = 20U; off + 6U <= data.size(); off += 6U) {
            IpAddress::V4Bytes ip{std::to_integer<std::uint8_t>(data[off]),
                                  std::to_integer<std::uint8_t>(data[off + 1U]),
                                  std::to_integer<std::uint8_t>(data[off + 2U]),
                                  std::to_integer<std::uint8_t>(data[off + 3U])};
            const std::uint16_t port = ReadBe16(data.data() + off + 4U);
            if (port != 0U) {
                resp.peers.push_back(Endpoint{IpAddress(ip), port});
            }
        }
    }
    return resp;
}

std::vector<std::byte> UdpTrackerCodec::BuildScrapeRequest(std::uint64_t connection_id,
                                                           std::uint32_t transaction_id,
                                                           std::span<const InfoHash> info_hashes) {
    std::vector<std::byte> pkt(16U + info_hashes.size() * 20U);
    WriteBe64(pkt.data(), connection_id);
    WriteBe32(pkt.data() + 8, 2U); // scrape
    WriteBe32(pkt.data() + 12, transaction_id);
    for (std::size_t i = 0; i < info_hashes.size(); ++i) {
        std::memcpy(pkt.data() + 16U + i * 20U, info_hashes[i].data(), 20U);
    }
    return pkt;
}

Result<std::vector<TrackerScrapeStats>>
UdpTrackerCodec::ParseScrapeResponse(std::span<const std::byte> data,
                                     std::uint32_t expected_transaction_id,
                                     std::size_t expected_count) {
    if (data.size() < 8U) {
        return MakeError(ErrorCode::ProtocolError, "UDP tracker scrape response too short");
    }
    const std::uint32_t action = ReadBe32(data.data());
    const std::uint32_t tx_id = ReadBe32(data.data() + 4);
    if (tx_id != expected_transaction_id) {
        return MakeError(ErrorCode::ProtocolError, "UDP tracker scrape transaction_id mismatch");
    }
    if (action == 3U) {
        const std::string msg(reinterpret_cast<const char*>(data.data() + 8), data.size() - 8U);
        return MakeError(ErrorCode::ProtocolError, std::format("UDP tracker error: {}", msg));
    }
    if (action != 2U || data.size() < 8U + expected_count * 12U) {
        return MakeError(ErrorCode::ProtocolError, "Invalid UDP tracker scrape response");
    }

    std::vector<TrackerScrapeStats> out;
    out.reserve(expected_count);
    for (std::size_t i = 0; i < expected_count; ++i) {
        const std::size_t off = 8U + i * 12U;
        TrackerScrapeStats stats;
        stats.seeders = ReadBe32(data.data() + off);
        stats.completed = ReadBe32(data.data() + off + 4U);
        stats.leechers = ReadBe32(data.data() + off + 8U);
        out.push_back(stats);
    }
    return out;
}

namespace {

template <typename Fn>
auto ExecuteUdpExchange(std::string_view url, std::chrono::milliseconds timeout,
                        const BindConfig* bind_cfg, const ProxySettings* proxy,
                        AddressFamilyFilter family_filter, Fn&& fn)
    -> decltype(fn(
        std::uint64_t{}, Endpoint{},
        std::declval<const std::function<Result<void>(std::span<const std::byte>)>&>(),
        std::declval<const std::function<Result<std::size_t>(std::span<std::byte>)>&>())) {
    if (bind_cfg != nullptr && bind_cfg->IsBlocked()) {
        return MakeError(ErrorCode::NetworkError, "UDP tracker halted by interface kill-switch");
    }
    auto parsed = ParseUrl(url);
    if (!parsed || parsed->scheme != "udp") {
        return MakeError(ErrorCode::InvalidArgument, "Invalid UDP tracker URL");
    }

    const bool use_socks5 = proxy != nullptr && proxy->enabled && proxy->type == ProxyType::Socks5;
    std::optional<Socks5UdpAssociation> assoc;
    if (use_socks5) {
        auto a = Socks5UdpAssociateBlocking(*proxy, timeout);
        if (!a) {
            return std::unexpected(a.error());
        }
        assoc = std::move(*a);
    }

    auto endpoints = ResolveHost(parsed->host, parsed->port);
    if (!endpoints || endpoints->empty()) {
        return MakeError(ErrorCode::NetworkError, "Failed to resolve UDP tracker host");
    }

    const Endpoint* target = nullptr;
    for (const auto& ep : *endpoints) {
        if (family_filter == AddressFamilyFilter::Ipv4Only && ep.ip.IsV6()) {
            continue;
        }
        if (family_filter == AddressFamilyFilter::Ipv6Only && ep.ip.IsV4()) {
            continue;
        }
        if (!use_socks5 && bind_cfg != nullptr && bind_cfg->restricted &&
            !bind_cfg->ForFamily(ep.ip.IsV6()).has_value()) {
            continue;
        }
        if (ep.ip.IsV4()) {
            target = &ep;
            break;
        }
        if (target == nullptr) {
            target = &ep;
        }
    }
    if (target == nullptr) {
        return MakeError(ErrorCode::NetworkError,
                         "No UDP tracker endpoint matches bound interface IP family");
    }

    const bool use_v6_sock = use_socks5 ? assoc->relay_endpoint.ip.IsV6() : target->ip.IsV6();
    auto sock = NativeSocket::CreateUdp(use_v6_sock);
    if (!sock) {
        return std::unexpected(sock.error());
    }
    if (auto r = sock->SetNonBlocking(true); !r) {
        return std::unexpected(r.error());
    }
    if (!use_socks5 && bind_cfg != nullptr && bind_cfg->restricted) {
        const auto bind_ip = bind_cfg->ForFamily(target->ip.IsV6());
        if (!bind_ip.has_value()) {
            return MakeError(ErrorCode::NetworkError,
                             "Bound interface lacks matching IP family for UDP tracker");
        }
        if (auto b = sock->Bind(Endpoint{*bind_ip, 0}); !b) {
            return std::unexpected(b.error());
        }
    }
    auto poller = Poller::Create();
    if (!poller || !poller->Add(sock->NativeHandle(), PollEvents::Read)) {
        return MakeError(ErrorCode::NetworkError, "Failed to initialize UDP tracker poller");
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const std::function<Result<void>(std::span<const std::byte>)> send_packet =
        [&](std::span<const std::byte> payload) -> Result<void> {
        if (use_socks5) {
            auto wrapped = EncodeSocks5UdpDatagram(*target, payload);
            if (!wrapped) {
                return std::unexpected(wrapped.error());
            }
            auto s = sock->SendTo(*wrapped, assoc->relay_endpoint);
            if (!s) {
                return std::unexpected(s.error());
            }
            return {};
        }
        auto s = sock->SendTo(payload, *target);
        if (!s) {
            return std::unexpected(s.error());
        }
        return {};
    };

    const std::function<Result<std::size_t>(std::span<std::byte>)> wait_recv =
        [&](std::span<std::byte> buf) -> Result<std::size_t> {
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (rem.count() <= 0) {
            return MakeError(ErrorCode::Timeout, "UDP tracker timed out");
        }
        auto ev = poller->Poll(rem);
        if (!ev || ev->empty()) {
            return MakeError(ErrorCode::Timeout, "UDP tracker poll timed out");
        }
        if (use_socks5) {
            std::array<std::byte, 4608> raw_buf{};
            auto rec = sock->RecvFrom(raw_buf);
            if (!rec) {
                return std::unexpected(rec.error());
            }
            if (!rec->has_value()) {
                return MakeError(ErrorCode::Timeout, "UDP tracker no datagram");
            }
            auto unwrapped =
                ParseSocks5UdpDatagram(std::span<const std::byte>(raw_buf.data(), (*rec)->first));
            if (!unwrapped) {
                return std::unexpected(unwrapped.error());
            }
            const std::size_t copy_len = std::min(buf.size(), unwrapped->second.size());
            std::memcpy(buf.data(), unwrapped->second.data(), copy_len);
            return copy_len;
        }
        auto rec = sock->RecvFrom(buf);
        if (!rec) {
            return std::unexpected(rec.error());
        }
        if (!rec->has_value()) {
            return MakeError(ErrorCode::Timeout, "UDP tracker no datagram");
        }
        return (*rec)->first;
    };

    const std::uint32_t conn_tx = RandomTxId();
    const auto conn_req = UdpTrackerCodec::BuildConnectRequest(conn_tx);
    if (auto s = send_packet(conn_req); !s) {
        return std::unexpected(s.error());
    }

    std::array<std::byte, 4096> recv_buf{};
    auto n1 = wait_recv(recv_buf);
    if (!n1) {
        return std::unexpected(n1.error());
    }
    auto conn_id = UdpTrackerCodec::ParseConnectResponse(
        std::span<const std::byte>(recv_buf.data(), *n1), conn_tx);
    if (!conn_id) {
        return std::unexpected(conn_id.error());
    }
    return fn(*conn_id, *target, send_packet, wait_recv);
}

} // namespace

Result<TrackerResponse> AnnounceUdpTracker(std::string_view url, const TrackerAnnounceRequest& req,
                                           std::chrono::milliseconds timeout,
                                           const BindConfig* bind_cfg, const ProxySettings* proxy) {
    auto single_udp = [&](AddressFamilyFilter fam) -> Result<TrackerResponse> {
        return ExecuteUdpExchange(
            url, timeout, bind_cfg, proxy, fam,
            [&](std::uint64_t conn_id, const Endpoint& target,
                const std::function<Result<void>(std::span<const std::byte>)>& send_packet,
                const std::function<Result<std::size_t>(std::span<std::byte>)>& wait_recv)
                -> Result<TrackerResponse> {
                const std::uint32_t ann_tx = RandomTxId();
                const auto ann_req = UdpTrackerCodec::BuildAnnounceRequest(conn_id, ann_tx, req);
                if (auto s = send_packet(ann_req); !s) {
                    return std::unexpected(s.error());
                }
                std::array<std::byte, 4096> recv_buf{};
                auto n2 = wait_recv(recv_buf);
                if (!n2) {
                    return std::unexpected(n2.error());
                }
                return UdpTrackerCodec::ParseAnnounceResponse(
                    std::span<const std::byte>(recv_buf.data(), *n2), ann_tx, target.ip.IsV6());
            });
    };

    auto parsed = ParseUrl(url);
    if (parsed) {
        auto endpoints = ResolveHost(parsed->host, parsed->port);
        if (endpoints && !endpoints->empty()) {
            bool has_v4 = false;
            bool has_v6 = false;
            for (const auto& ep : *endpoints) {
                if (bind_cfg != nullptr && bind_cfg->restricted &&
                    !bind_cfg->ForFamily(ep.ip.IsV6()).has_value()) {
                    continue;
                }
                if (ep.ip.IsV4()) {
                    has_v4 = true;
                } else {
                    has_v6 = true;
                }
            }
            if (has_v4 && has_v6) {
                auto r4 = single_udp(AddressFamilyFilter::Ipv4Only);
                auto r6 = single_udp(AddressFamilyFilter::Ipv6Only);
                if (r4.has_value() && r6.has_value()) {
                    MergeTrackerResponses(*r4, std::move(*r6));
                    return r4;
                }
                if (r4.has_value()) {
                    return r4;
                }
                if (r6.has_value()) {
                    return r6;
                }
                return r4;
            }
        }
    }
    return single_udp(AddressFamilyFilter::Any);
}

Result<TrackerScrapeStats> ScrapeUdpTracker(std::string_view url, const InfoHash& info_hash,
                                            std::chrono::milliseconds timeout,
                                            const BindConfig* bind_cfg,
                                            const ProxySettings* proxy) {
    return ExecuteUdpExchange(
        url, timeout, bind_cfg, proxy, AddressFamilyFilter::Any,
        [&](std::uint64_t conn_id, const Endpoint&,
            const std::function<Result<void>(std::span<const std::byte>)>& send_packet,
            const std::function<Result<std::size_t>(std::span<std::byte>)>& wait_recv)
            -> Result<TrackerScrapeStats> {
            const std::uint32_t scrape_tx = RandomTxId();
            const std::array<InfoHash, 1> hashes{info_hash};
            const auto scrape_req = UdpTrackerCodec::BuildScrapeRequest(conn_id, scrape_tx, hashes);
            if (auto s = send_packet(scrape_req); !s) {
                return std::unexpected(s.error());
            }
            std::array<std::byte, 4096> recv_buf{};
            auto n2 = wait_recv(recv_buf);
            if (!n2) {
                return std::unexpected(n2.error());
            }
            auto parsed = UdpTrackerCodec::ParseScrapeResponse(
                std::span<const std::byte>(recv_buf.data(), *n2), scrape_tx, 1U);
            if (!parsed) {
                return std::unexpected(parsed.error());
            }
            return (*parsed)[0];
        });
}

} // namespace harbour
