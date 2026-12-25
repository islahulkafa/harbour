#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <thread>
#include <vector>

#include "net/http_proxy.hpp"
#include "net/socks5.hpp"
#include "peer/http_proxy_transport.hpp"
#include "peer/socks5_transport.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "tracker/http_client.hpp"

namespace harbour {
namespace {

TEST(Socks5CodecTest, GreetingAndMethodSelection) {
    const auto g = EncodeSocks5Greeting(true);
    ASSERT_EQ(g.size(), 4U);
    EXPECT_EQ(std::to_integer<std::uint8_t>(g[0]), 0x05U);
    EXPECT_EQ(std::to_integer<std::uint8_t>(g[1]), 0x02U);
    EXPECT_EQ(std::to_integer<std::uint8_t>(g[2]), 0x00U);
    EXPECT_EQ(std::to_integer<std::uint8_t>(g[3]), 0x02U);

    std::size_t consumed = 0;
    const std::array<std::byte, 1> partial{std::byte{0x05}};
    auto p_res = ParseSocks5MethodSelection(partial, consumed);
    ASSERT_TRUE(p_res.has_value());
    EXPECT_FALSE(p_res->has_value());

    const std::array<std::byte, 2> ok_rep{std::byte{0x05}, std::byte{0x02}};
    auto ok_res = ParseSocks5MethodSelection(ok_rep, consumed);
    ASSERT_TRUE(ok_res.has_value());
    ASSERT_TRUE(ok_res->has_value());
    EXPECT_EQ(**ok_res, 0x02U);
    EXPECT_EQ(consumed, 2U);

    const std::array<std::byte, 2> rej{std::byte{0x05}, std::byte{0xFF}};
    EXPECT_FALSE(ParseSocks5MethodSelection(rej, consumed).has_value());
}

TEST(Socks5CodecTest, UserPassAndConnectCodec) {
    auto auth = EncodeSocks5UserPassAuth("alice", "secret");
    ASSERT_TRUE(auth.has_value());
    EXPECT_EQ(auth->size(), 14U);

    std::size_t consumed = 0;
    const std::array<std::byte, 2> auth_ok{std::byte{0x01}, std::byte{0x00}};
    auto ar = ParseSocks5UserPassReply(auth_ok, consumed);
    ASSERT_TRUE(ar.has_value());
    EXPECT_TRUE(*ar);

    const std::array<std::byte, 2> auth_bad{std::byte{0x01}, std::byte{0x01}};
    EXPECT_FALSE(ParseSocks5UserPassReply(auth_bad, consumed).has_value());

    auto req_v4 = EncodeSocks5ConnectRequest("127.0.0.1", 6881, false);
    ASSERT_TRUE(req_v4.has_value());
    EXPECT_EQ(req_v4->size(), 10U);
    EXPECT_EQ(std::to_integer<std::uint8_t>((*req_v4)[3]), 0x01U);

    auto req_dom = EncodeSocks5ConnectRequest("tracker.example.org", 80, true);
    ASSERT_TRUE(req_dom.has_value());
    EXPECT_EQ(std::to_integer<std::uint8_t>((*req_dom)[3]), 0x03U);
    EXPECT_EQ(req_dom->size(), 4U + 1U + 19U + 2U);

    const std::array<std::byte, 10> rep_ok{
        std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}, std::byte{127},
        std::byte{0},    std::byte{0},    std::byte{1},    std::byte{0x1A}, std::byte{0xE1}};
    auto cr = ParseSocks5ConnectReply(rep_ok, consumed);
    ASSERT_TRUE(cr.has_value());
    EXPECT_TRUE(*cr);
    EXPECT_EQ(consumed, 10U);

    const std::array<std::byte, 10> rep_refused{
        std::byte{0x05}, std::byte{0x05}, std::byte{0x00}, std::byte{0x01}, std::byte{0},
        std::byte{0},    std::byte{0},    std::byte{0},    std::byte{0},    std::byte{0}};
    EXPECT_FALSE(ParseSocks5ConnectReply(rep_refused, consumed).has_value());
}

TEST(Socks5TransportTest, RelaysHttpAndNonBlockingPeerThroughLoopbackProxy) {
    EnsureSocketRuntime();

    // Target HTTP / echo server on loopback
    auto target_listener = NativeSocket::CreateTcp(false);
    ASSERT_TRUE(target_listener.has_value());
    ASSERT_TRUE(target_listener->Bind(Endpoint{IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(target_listener->Listen(4).has_value());
    const auto target_ep = target_listener->LocalEndpoint();
    ASSERT_TRUE(target_ep.has_value());

    // Mock SOCKS5 server on loopback requiring user/pass ("u"/"p")
    auto proxy_listener = NativeSocket::CreateTcp(false);
    ASSERT_TRUE(proxy_listener.has_value());
    ASSERT_TRUE(proxy_listener->Bind(Endpoint{IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(proxy_listener->Listen(4).has_value());
    const auto proxy_ep = proxy_listener->LocalEndpoint();
    ASSERT_TRUE(proxy_ep.has_value());

    std::jthread target_thread([&](std::stop_token) {
        for (int i = 0; i < 2; ++i) {
            auto acc = target_listener->Accept();
            if (!acc || !acc->has_value()) {
                break;
            }
            NativeSocket s = std::move((*acc)->first);
            std::array<std::byte, 1024> buf{};
            auto r = s.Recv(buf);
            if (r && r->bytes > 0) {
                if (i == 0) {
                    const std::string http =
                        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
                    (void)s.Send(std::as_bytes(std::span<const char>(http)));
                } else {
                    (void)s.Send(std::span<const std::byte>(buf.data(), r->bytes));
                }
            }
        }
    });

    std::jthread proxy_thread([&](std::stop_token) {
        auto recv_exact = [](NativeSocket& s, std::size_t n) {
            std::vector<std::byte> out(n);
            std::size_t got = 0;
            while (got < n) {
                auto r = s.Recv(std::span<std::byte>(out).subspan(got));
                if (!r || r->bytes == 0U) {
                    return std::vector<std::byte>{};
                }
                got += r->bytes;
            }
            return out;
        };
        for (int i = 0; i < 2; ++i) {
            auto acc = proxy_listener->Accept();
            if (!acc || !acc->has_value()) {
                break;
            }
            NativeSocket client = std::move((*acc)->first);
            const auto hdr = recv_exact(client, 2U);
            if (hdr.size() != 2U)
                break;
            const auto methods = recv_exact(client, std::to_integer<std::size_t>(hdr[1]));
            (void)methods;
            const std::array<std::byte, 2> sel{std::byte{0x05}, std::byte{0x02}};
            (void)client.Send(sel);

            const auto ah = recv_exact(client, 2U);
            const auto u = recv_exact(client, std::to_integer<std::size_t>(ah[1]));
            const auto pl = recv_exact(client, 1U);
            const auto p = recv_exact(client, std::to_integer<std::size_t>(pl[0]));
            const bool ok = u.size() == 1U && u[0] == std::byte{'u'} && p.size() == 1U &&
                            p[0] == std::byte{'p'};
            const std::array<std::byte, 2> auth_rep{std::byte{0x01},
                                                    ok ? std::byte{0x00} : std::byte{0x01}};
            (void)client.Send(auth_rep);
            if (!ok)
                continue;

            const auto req_hdr = recv_exact(client, 4U);
            const auto atyp = std::to_integer<std::uint8_t>(req_hdr[3]);
            if (atyp == 0x01U) {
                (void)recv_exact(client, 6U);
            } else if (atyp == 0x03U) {
                const auto dlen = recv_exact(client, 1U);
                (void)recv_exact(client, std::to_integer<std::size_t>(dlen[0]) + 2U);
            }

            auto upstream = NativeSocket::CreateTcp(false);
            if (!upstream || !upstream->Connect(*target_ep))
                break;
            const std::array<std::byte, 10> rep{
                std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}, std::byte{127},
                std::byte{0},    std::byte{0},    std::byte{1},    std::byte{0},    std::byte{0}};
            (void)client.Send(rep);

            std::array<std::byte, 1024> buf{};
            auto cr = client.Recv(buf);
            if (cr && cr->bytes > 0) {
                (void)upstream->Send(std::span<const std::byte>(buf.data(), cr->bytes));
                auto ur = upstream->Recv(buf);
                if (ur && ur->bytes > 0) {
                    (void)client.Send(std::span<const std::byte>(buf.data(), ur->bytes));
                }
            }
        }
    });

    ProxySettings proxy;
    proxy.enabled = true;
    proxy.host = "127.0.0.1";
    proxy.port = proxy_ep->port;
    proxy.username = "u";
    proxy.password = "p";

    const std::string url = std::format("http://127.0.0.1:{}/announce", target_ep->port);
    auto http_res = HttpClient::Get(url, std::chrono::milliseconds(3000), 1, &proxy);
    ASSERT_TRUE(http_res.has_value());
    EXPECT_EQ(http_res->status_code, 200);
    EXPECT_EQ(
        std::string(reinterpret_cast<const char*>(http_res->body.data()), http_res->body.size()),
        "hello");

    auto socks_tr = Socks5Transport::ConnectNonBlocking(proxy, *target_ep);
    ASSERT_TRUE(socks_tr.has_value());
    EXPECT_EQ(socks_tr->Kind(), TransportKind::Socks5Tcp);
    auto poller = Poller::Create();
    ASSERT_TRUE(poller.has_value());
    ASSERT_TRUE(
        poller->Add(socks_tr->NativeHandle(), socks_tr->ConnectingPollEvents()).has_value());
    while (!socks_tr->IsConnected()) {
        (void)poller->Update(socks_tr->NativeHandle(), socks_tr->ConnectingPollEvents());
        auto ev = poller->Poll(std::chrono::milliseconds(100));
        ASSERT_TRUE(ev.has_value());
        auto step = socks_tr->StepConnect();
        ASSERT_TRUE(step.has_value());
    }
    const std::string msg = "ping_socks5";
    ASSERT_TRUE(socks_tr->Send(std::as_bytes(std::span<const char>(msg))).has_value());
    (void)poller->Update(socks_tr->NativeHandle(), PollEvents::Read);
    auto rev = poller->Poll(std::chrono::milliseconds(1000));
    ASSERT_TRUE(rev.has_value() && !rev->empty());
    std::array<std::byte, 64> rx{};
    auto r = socks_tr->Recv(rx);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(rx.data()), r->bytes), "ping_socks5");
}

TEST(Socks5CodecTest, UdpAssociateAndDatagramCodec) {
    auto req = EncodeSocks5UdpAssociateRequest("0.0.0.0", 0);
    ASSERT_TRUE(req.has_value());
    ASSERT_EQ(req->size(), 10U);
    EXPECT_EQ((*req)[0], std::byte{0x05});
    EXPECT_EQ((*req)[1], std::byte{0x03});
    EXPECT_EQ((*req)[3], std::byte{0x01});

    const std::array<std::byte, 10> rep{
        std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}, std::byte{127},
        std::byte{0},    std::byte{0},    std::byte{1},    std::byte{0x1F}, std::byte{0x90}};
    std::size_t consumed = 0;
    auto parsed_rep = ParseSocks5UdpAssociateReply(rep, consumed);
    ASSERT_TRUE(parsed_rep.has_value());
    ASSERT_TRUE(parsed_rep->has_value());
    EXPECT_EQ(consumed, 10U);
    EXPECT_EQ((*parsed_rep)->ip, IpAddress::LoopbackV4());
    EXPECT_EQ((*parsed_rep)->port, 8080U);

    const Endpoint dst{IpAddress::LoopbackV4(), 6969};
    const std::string payload_str = "udp_tracker_hello";
    const auto payload = std::as_bytes(std::span<const char>(payload_str));
    auto dgram = EncodeSocks5UdpDatagram(dst, payload);
    ASSERT_TRUE(dgram.has_value());
    auto unwrapped = ParseSocks5UdpDatagram(*dgram);
    ASSERT_TRUE(unwrapped.has_value());
    EXPECT_EQ(unwrapped->first, dst);
    EXPECT_EQ(unwrapped->second.size(), payload.size());
    EXPECT_EQ(std::memcmp(unwrapped->second.data(), payload.data(), payload.size()), 0);

    auto frag = *dgram;
    frag[2] = std::byte{0x01};
    EXPECT_FALSE(ParseSocks5UdpDatagram(frag).has_value());
}

TEST(HttpProxyCodecTest, ConnectRequestAndResponse) {
    auto req = EncodeHttpConnectRequest("tracker.example.com", 443, "alice", "secret");
    ASSERT_TRUE(req.has_value());
    const std::string req_str(reinterpret_cast<const char*>(req->data()), req->size());
    EXPECT_NE(req_str.find("CONNECT tracker.example.com:443 HTTP/1.1\r\n"), std::string::npos);
    EXPECT_NE(req_str.find("Proxy-Authorization: Basic YWxpY2U6c2VjcmV0\r\n"), std::string::npos);

    auto v6_req = EncodeHttpConnectRequest("::1", 6881, "", "");
    ASSERT_TRUE(v6_req.has_value());
    const std::string v6_str(reinterpret_cast<const char*>(v6_req->data()), v6_req->size());
    EXPECT_NE(v6_str.find("CONNECT [::1]:6881 HTTP/1.1\r\n"), std::string::npos);
    EXPECT_EQ(v6_str.find("Proxy-Authorization:"), std::string::npos);

    const std::string partial = "HTTP/1.1 200 Connection Established\r\n";
    auto p_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(partial)));
    ASSERT_TRUE(p_res.has_value());
    EXPECT_FALSE(p_res->has_value());

    const std::string ok = "HTTP/1.1 200 Connection Established\r\nProxy-Agent: test\r\n\r\n";
    auto ok_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(ok)));
    ASSERT_TRUE(ok_res.has_value());
    ASSERT_TRUE(ok_res->has_value());
    EXPECT_EQ(**ok_res, ok.size());

    const std::string auth_err = "HTTP/1.1 407 Proxy Authentication Required\r\n\r\n";
    auto auth_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(auth_err)));
    ASSERT_FALSE(auth_res.has_value());
    EXPECT_EQ(auth_res.error().code, ErrorCode::PermissionDenied);

    const std::string bad_gw = "HTTP/1.1 502 Bad Gateway\r\n\r\n";
    auto gw_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(bad_gw)));
    ASSERT_FALSE(gw_res.has_value());
    EXPECT_EQ(gw_res.error().code, ErrorCode::NetworkError);

    const std::string oversized(16385U, 'A');
    auto ov_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(oversized)));
    ASSERT_FALSE(ov_res.has_value());
    EXPECT_EQ(ov_res.error().code, ErrorCode::ProtocolError);

    EXPECT_FALSE(EncodeHttpConnectRequest("bad\r\nhost", 443, "", "").has_value());
    EXPECT_FALSE(
        EncodeHttpConnectRequest("tracker.example.com", 443, "user\r\n", "pass").has_value());
    EXPECT_FALSE(
        EncodeHttpConnectRequest("tracker.example.com", 443, "user", "pass\n").has_value());
    EXPECT_FALSE(EncodeHttpConnectRequest("", 443, "", "").has_value());
    EXPECT_FALSE(EncodeHttpConnectRequest("tracker.example.com", 0, "", "").has_value());

    const std::string ok_with_tail = "HTTP/1.1 200 OK\r\n\r\nTRAILING_BYTES";
    auto tail_res = ParseHttpConnectResponse(std::as_bytes(std::span<const char>(ok_with_tail)));
    ASSERT_TRUE(tail_res.has_value());
    ASSERT_TRUE(tail_res->has_value());
    EXPECT_EQ(ok_with_tail.substr(**tail_res), "TRAILING_BYTES");
}

TEST(HttpProxyIntegrationUnitTest, HttpClientAndPeerTransportThroughMockHttpConnectProxy) {
    auto target_listener = NativeSocket::CreateTcp(false);
    ASSERT_TRUE(target_listener.has_value());
    ASSERT_TRUE(target_listener->Bind(Endpoint{IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(target_listener->Listen(4).has_value());
    const auto target_ep = target_listener->LocalEndpoint();
    ASSERT_TRUE(target_ep.has_value());

    auto proxy_listener = NativeSocket::CreateTcp(false);
    ASSERT_TRUE(proxy_listener.has_value());
    ASSERT_TRUE(proxy_listener->Bind(Endpoint{IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(proxy_listener->Listen(4).has_value());
    const auto proxy_ep = proxy_listener->LocalEndpoint();
    ASSERT_TRUE(proxy_ep.has_value());

    std::jthread target_thread([&](std::stop_token) {
        for (int i = 0; i < 2; ++i) {
            auto acc = target_listener->Accept();
            if (!acc || !acc->has_value())
                break;
            NativeSocket s = std::move((*acc)->first);
            std::array<std::byte, 1024> buf{};
            auto r = s.Recv(buf);
            if (r && r->bytes > 0) {
                if (i == 0) {
                    const std::string http =
                        "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\npong";
                    (void)s.Send(std::as_bytes(std::span<const char>(http)));
                } else {
                    (void)s.Send(std::span<const std::byte>(buf.data(), r->bytes));
                }
            }
        }
    });

    std::jthread proxy_thread([&](std::stop_token) {
        for (int i = 0; i < 2; ++i) {
            auto acc = proxy_listener->Accept();
            if (!acc || !acc->has_value())
                break;
            NativeSocket client = std::move((*acc)->first);
            std::string req_buf;
            std::array<std::byte, 512> tmp{};
            while (req_buf.find("\r\n\r\n") == std::string::npos) {
                auto r = client.Recv(tmp);
                if (!r || r->bytes == 0U)
                    break;
                req_buf.append(reinterpret_cast<const char*>(tmp.data()), r->bytes);
            }
            const bool auth_ok =
                req_buf.find("Proxy-Authorization: Basic dTpw\r\n") != std::string::npos;
            if (!auth_ok) {
                const std::string deny = "HTTP/1.1 407 Proxy Authentication Required\r\n\r\n";
                (void)client.Send(std::as_bytes(std::span<const char>(deny)));
                continue;
            }
            auto upstream = NativeSocket::CreateTcp(false);
            if (!upstream || !upstream->Connect(*target_ep))
                continue;
            const std::string ok = "HTTP/1.1 200 Connection Established\r\n\r\n";
            (void)client.Send(std::as_bytes(std::span<const char>(ok)));

            (void)client.SetNonBlocking(true);
            (void)upstream->SetNonBlocking(true);
            for (int tick = 0; tick < 200; ++tick) {
                std::array<std::byte, 1024> b1{};
                auto c_r = client.Recv(b1);
                if (c_r && c_r->bytes > 0) {
                    (void)upstream->Send(std::span<const std::byte>(b1.data(), c_r->bytes));
                }
                if (c_r && c_r->closed && c_r->bytes == 0U)
                    break;
                std::array<std::byte, 1024> b2{};
                auto u_r = upstream->Recv(b2);
                if (u_r && u_r->bytes > 0) {
                    (void)client.Send(std::span<const std::byte>(b2.data(), u_r->bytes));
                }
                if (u_r && u_r->closed && u_r->bytes == 0U)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
    });

    ProxySettings proxy{};
    proxy.enabled = true;
    proxy.type = ProxyType::Http;
    proxy.host = "127.0.0.1";
    proxy.port = proxy_ep->port;
    proxy.username = "u";
    proxy.password = "p";

    const std::string url = std::format("http://127.0.0.1:{}/announce", target_ep->port);
    auto http_res = HttpClient::Get(url, std::chrono::milliseconds(3000), 1, &proxy);
    ASSERT_TRUE(http_res.has_value());
    EXPECT_EQ(http_res->status_code, 200);
    EXPECT_EQ(
        std::string(reinterpret_cast<const char*>(http_res->body.data()), http_res->body.size()),
        "pong");

    auto http_tr = HttpProxyTransport::ConnectNonBlocking(proxy, *target_ep);
    ASSERT_TRUE(http_tr.has_value());
    EXPECT_EQ(http_tr->Kind(), TransportKind::HttpProxyTcp);
    auto poller = Poller::Create();
    ASSERT_TRUE(poller.has_value());
    ASSERT_TRUE(poller->Add(http_tr->NativeHandle(), http_tr->ConnectingPollEvents()).has_value());
    while (!http_tr->IsConnected()) {
        (void)poller->Update(http_tr->NativeHandle(), http_tr->ConnectingPollEvents());
        auto ev = poller->Poll(std::chrono::milliseconds(100));
        ASSERT_TRUE(ev.has_value());
        auto step = http_tr->StepConnect();
        ASSERT_TRUE(step.has_value());
    }
    const std::string msg = "ping_http_proxy";
    ASSERT_TRUE(http_tr->Send(std::as_bytes(std::span<const char>(msg))).has_value());
    (void)poller->Update(http_tr->NativeHandle(), PollEvents::Read);
    auto rev = poller->Poll(std::chrono::milliseconds(1000));
    ASSERT_TRUE(rev.has_value() && !rev->empty());
    std::array<std::byte, 64> rx{};
    auto r = http_tr->Recv(rx);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(rx.data()), r->bytes), "ping_http_proxy");
}

} // namespace
} // namespace harbour
