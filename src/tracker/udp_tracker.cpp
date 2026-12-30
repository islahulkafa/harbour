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
#include "tracker/tracker_ffi.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] std::uint32_t RandomTxId() noexcept {
    std::array<std::byte, 4> buf{};
    (void)FillRandomBytes(buf);
    return ReadBe32(buf.data());
}

} // namespace

std::array<std::byte, 16>
UdpTrackerCodec::BuildConnectRequest(std::uint32_t transaction_id) noexcept {
    std::array<std::byte, 16> packet{};
    (void)harbour_rs_udp_tracker_connect_request(transaction_id,
                                                 reinterpret_cast<std::uint8_t*>(packet.data()));
    return packet;
}

Result<std::uint64_t> UdpTrackerCodec::ParseConnectResponse(std::span<const std::byte> data,
                                                            std::uint32_t expected_transaction_id) {
    std::uint64_t out = 0;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_udp_tracker_connect_parse(
        tracker_ffi::ByteView(data), expected_transaction_id, &out, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return out;
}

std::array<std::byte, 98>
UdpTrackerCodec::BuildAnnounceRequest(std::uint64_t connection_id, std::uint32_t transaction_id,
                                      const TrackerAnnounceRequest& req) noexcept {
    const auto wire = tracker_ffi::ToFfi(req);
    std::array<std::byte, 98> packet{};
    (void)harbour_rs_udp_tracker_announce_request(connection_id, transaction_id, &wire,
                                                  reinterpret_cast<std::uint8_t*>(packet.data()));
    return packet;
}

Result<TrackerResponse>
UdpTrackerCodec::ParseAnnounceResponse(std::span<const std::byte> data,
                                       std::uint32_t expected_transaction_id, bool ipv6) {
    HarbourTrackerResponse response{};
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_udp_tracker_announce_parse(
        tracker_ffi::ByteView(data), expected_transaction_id, ipv6, &response, &error.raw);
    const ffi::ScopedEndpointList peers(response.peers);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    return tracker_ffi::FromFfi(response);
}

std::vector<std::byte> UdpTrackerCodec::BuildScrapeRequest(std::uint64_t connection_id,
                                                           std::uint32_t transaction_id,
                                                           std::span<const InfoHash> info_hashes) {
    static_assert(sizeof(InfoHash) == 20U);
    ffi::ScopedFfiBytes out;
    const auto* wire = reinterpret_cast<const std::uint8_t (*)[20]>(info_hashes.data());
    if (harbour_rs_udp_tracker_scrape_request(connection_id, transaction_id, wire,
                                              info_hashes.size(), &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<std::vector<TrackerScrapeStats>>
UdpTrackerCodec::ParseScrapeResponse(std::span<const std::byte> data,
                                     std::uint32_t expected_transaction_id,
                                     std::size_t expected_count) {
    ffi::ScopedFfiHandle<HarbourScrapeList, harbour_rs_free_scrape_list> out;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_udp_tracker_scrape_parse(
        tracker_ffi::ByteView(data), expected_transaction_id, expected_count, &out.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    std::vector<TrackerScrapeStats> result;
    result.reserve(out.raw.len);
    for (std::size_t i = 0; i < out.raw.len; ++i) {
        result.push_back(tracker_ffi::FromFfi(out.raw.items[i]));
    }
    return result;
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
