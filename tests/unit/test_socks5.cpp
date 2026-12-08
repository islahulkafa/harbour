#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <thread>
#include <vector>

#include "net/socks5.hpp"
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
        std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
        std::byte{127}, std::byte{0}, std::byte{0}, std::byte{1},
        std::byte{0x1A}, std::byte{0xE1}
    };
    auto cr = ParseSocks5ConnectReply(rep_ok, consumed);
    ASSERT_TRUE(cr.has_value());
    EXPECT_TRUE(*cr);
    EXPECT_EQ(consumed, 10U);

    const std::array<std::byte, 10> rep_refused{
        std::byte{0x05}, std::byte{0x05}, std::byte{0x00}, std::byte{0x01},
        std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
        std::byte{0}, std::byte{0}
    };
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
            if (hdr.size() != 2U) break;
            const auto methods = recv_exact(client, std::to_integer<std::size_t>(hdr[1]));
            (void)methods;
            const std::array<std::byte, 2> sel{std::byte{0x05}, std::byte{0x02}};
            (void)client.Send(sel);

            const auto ah = recv_exact(client, 2U);
            const auto u = recv_exact(client, std::to_integer<std::size_t>(ah[1]));
            const auto pl = recv_exact(client, 1U);
            const auto p = recv_exact(client, std::to_integer<std::size_t>(pl[0]));
            const bool ok = u.size() == 1U && u[0] == std::byte{'u'} &&
                            p.size() == 1U && p[0] == std::byte{'p'};
            const std::array<std::byte, 2> auth_rep{
                std::byte{0x01}, ok ? std::byte{0x00} : std::byte{0x01}
            };
            (void)client.Send(auth_rep);
            if (!ok) continue;

            const auto req_hdr = recv_exact(client, 4U);
            const auto atyp = std::to_integer<std::uint8_t>(req_hdr[3]);
            if (atyp == 0x01U) {
                (void)recv_exact(client, 6U);
            } else if (atyp == 0x03U) {
                const auto dlen = recv_exact(client, 1U);
                (void)recv_exact(client, std::to_integer<std::size_t>(dlen[0]) + 2U);
            }

            auto upstream = NativeSocket::CreateTcp(false);
            if (!upstream || !upstream->Connect(*target_ep)) break;
            const std::array<std::byte, 10> rep{
                std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
                std::byte{127}, std::byte{0}, std::byte{0}, std::byte{1},
                std::byte{0}, std::byte{0}
            };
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
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(http_res->body.data()), http_res->body.size()), "hello");

    auto socks_tr = Socks5Transport::ConnectNonBlocking(proxy, *target_ep);
    ASSERT_TRUE(socks_tr.has_value());
    EXPECT_EQ(socks_tr->Kind(), TransportKind::Socks5Tcp);
    auto poller = Poller::Create();
    ASSERT_TRUE(poller.has_value());
    ASSERT_TRUE(poller->Add(socks_tr->NativeHandle(), socks_tr->ConnectingPollEvents()).has_value());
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

} // namespace
} // namespace harbour
