#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "tracker/http_client.hpp"
#include "tracker/http_tracker.hpp"
#include "tracker/tracker_manager.hpp"
#include "tracker/udp_tracker.hpp"
#include "tracker/url.hpp"

namespace {

std::span<const std::byte> AsBytes(std::string_view sv) {
    return {reinterpret_cast<const std::byte*>(sv.data()), sv.size()};
}

} // namespace

TEST(TrackerUrlTest, ParsesHttpHttpsUdpAndPercentEncodesBinary) {
    const auto u1 = harbour::ParseUrl("http://tracker.example.com:6969/announce?pass=1");
    ASSERT_TRUE(u1.has_value());
    EXPECT_EQ(u1->scheme, "http");
    EXPECT_EQ(u1->host, "tracker.example.com");
    EXPECT_EQ(u1->port, 6969U);
    EXPECT_EQ(u1->path_and_query, "/announce?pass=1");

    const auto u2 = harbour::ParseUrl("https://secure.test/ann");
    ASSERT_TRUE(u2.has_value());
    EXPECT_EQ(u2->port, 443U);

    const auto u3 = harbour::ParseUrl("udp://[2001:db8::1]:1337/announce");
    ASSERT_TRUE(u3.has_value());
    EXPECT_EQ(u3->scheme, "udp");
    EXPECT_EQ(u3->host, "2001:db8::1");
    EXPECT_EQ(u3->port, 1337U);

    const std::array<std::byte, 4> raw{
        std::byte{0x12}, std::byte{0x34}, std::byte{0x41}, std::byte{0xFF}
    };
    EXPECT_EQ(harbour::PercentEncodeBytes(raw), "%124A%ff");
}

TEST(HttpClientTest, ParsesChunkedHttpResponseAndAnnouncesAgainstLoopbackServer) {
    using namespace std::string_literals;
    const std::string body_bencode =
        "d8:intervali900e8:completei10e10:incompletei3e5:peers6:\x7f\x00\x00\x01\x1a\xe1" "e"s;
    const std::string raw_http =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n" +
        std::format("{:x}\r\n{}\r\n0\r\n\r\n", body_bencode.size(), body_bencode);

    const auto parsed_http = harbour::ParseHttpResponse(AsBytes(raw_http));
    ASSERT_TRUE(parsed_http.has_value());
    EXPECT_EQ(parsed_http->status_code, 200);

    const auto parsed_tr = harbour::ParseHttpTrackerResponse(parsed_http->body);
    ASSERT_TRUE(parsed_tr.has_value()) << parsed_tr.error().ToString();
    EXPECT_EQ(parsed_tr->interval_sec, 900U);
    EXPECT_EQ(parsed_tr->seeders, 10U);
    EXPECT_EQ(parsed_tr->leechers, 3U);
    ASSERT_EQ(parsed_tr->peers.size(), 1U);
    EXPECT_EQ(parsed_tr->peers[0].ToString(), "127.0.0.1:6881");

    // Live loopback TCP server test
    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(4).has_value());
    const auto ep = listener->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    std::jthread server_thread([&listener, &raw_http] {
        auto acc = listener->Accept();
        if (acc && acc->has_value()) {
            std::array<std::byte, 1024> req_buf{};
            (void)(*acc)->first.Recv(req_buf);
            (void)(*acc)->first.Send(AsBytes(raw_http));
        }
    });

    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0xAA});
    req.peer_id.fill(std::byte{0xBB});
    req.port = 51413;
    req.left = 4096;
    req.event = harbour::TrackerEvent::Started;

    const std::string url = std::format("http://127.0.0.1:{}/announce", ep->port);
    const auto resp = harbour::AnnounceHttpTracker(url, req, std::chrono::milliseconds(2000));
    ASSERT_TRUE(resp.has_value());
    ASSERT_EQ(resp->peers.size(), 1U);
    EXPECT_EQ(resp->peers[0].port, 6881U);
}

TEST(UdpTrackerTest, ConnectAndAnnounceRoundTripAgainstLoopbackUdpTracker) {
    auto server = harbour::NativeSocket::CreateUdp(false);
    ASSERT_TRUE(server.has_value());
    ASSERT_TRUE(server->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    const auto ep = server->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    std::jthread server_thread([&server] {
        std::array<std::byte, 256> buf{};
        // 1. Connect packet
        auto rec1 = server->RecvFrom(buf);
        if (!rec1 || !rec1->has_value() || (*rec1)->first < 16U) return;
        std::array<std::byte, 16> conn_resp{};
        // action=0 (connect)
        conn_resp[3] = std::byte{0};
        // copy transaction_id (bytes 12..15 -> bytes 4..7)
        std::copy_n(buf.data() + 12, 4, conn_resp.data() + 4);
        // connection_id = 0x0102030405060708
        for (int i = 0; i < 8; ++i) {
            conn_resp[8 + i] = static_cast<std::byte>(i + 1);
        }
        (void)server->SendTo(conn_resp, (*rec1)->second);

        // 2. Announce packet
        auto rec2 = server->RecvFrom(buf);
        if (!rec2 || !rec2->has_value() || (*rec2)->first < 98U) return;
        std::array<std::byte, 26> ann_resp{};
        // action=1
        ann_resp[3] = std::byte{1};
        // tx_id (bytes 12..15 -> bytes 4..7)
        std::copy_n(buf.data() + 12, 4, ann_resp.data() + 4);
        // interval=600 (0x258)
        ann_resp[10] = std::byte{0x02};
        ann_resp[11] = std::byte{0x58};
        // leechers=2, seeders=5
        ann_resp[15] = std::byte{2};
        ann_resp[19] = std::byte{5};
        // 1 compact peer: 127.0.0.1:6889 (0x1AE9)
        ann_resp[20] = std::byte{127};
        ann_resp[21] = std::byte{0};
        ann_resp[22] = std::byte{0};
        ann_resp[23] = std::byte{1};
        ann_resp[24] = std::byte{0x1A};
        ann_resp[25] = std::byte{0xE9};
        (void)server->SendTo(ann_resp, (*rec2)->second);
    });

    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0x11});
    req.peer_id.fill(std::byte{0x22});
    req.port = 51413;
    const std::string url = std::format("udp://127.0.0.1:{}/announce", ep->port);
    const auto resp = harbour::AnnounceUdpTracker(url, req, std::chrono::milliseconds(2000));
    ASSERT_TRUE(resp.has_value());
    EXPECT_EQ(resp->interval_sec, 600U);
    EXPECT_EQ(resp->leechers, 2U);
    EXPECT_EQ(resp->seeders, 5U);
    ASSERT_EQ(resp->peers.size(), 1U);
    EXPECT_EQ(resp->peers[0].ToString(), "127.0.0.1:6889");
}

TEST(TrackerManagerTest, FailsOverAcrossBep12Tiers) {
    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(4).has_value());
    const auto ep = listener->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    using namespace std::string_literals;
    const std::string body_bencode = "d8:intervali60e5:peers6:\x7f\x00\x00\x01\x1a\xe2" "e"s;
    const std::string raw_http =
        "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body_bencode.size()) + "\r\n\r\n" +
        body_bencode;

    std::jthread server_thread([&listener, &raw_http] {
        auto acc = listener->Accept();
        if (acc && acc->has_value()) {
            std::array<std::byte, 1024> req_buf{};
            (void)(*acc)->first.Recv(req_buf);
            (void)(*acc)->first.Send(AsBytes(raw_http));
        }
    });

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    harbour::TrackerManager mgr([&poller] { poller->WakeUp(); });
    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0x55});
    req.peer_id.fill(std::byte{0x66});
    req.port = 51413;

    // Dead tier-0 URL followed by working tier-1 URL
    const std::vector<std::vector<std::string>> tiers{
        {"http://127.0.0.1:1/dead"},
        {std::format("http://127.0.0.1:{}/announce", ep->port)}
    };
    mgr.RegisterTorrent(7, tiers);
    mgr.RequestAnnounce(7, req);

    std::vector<harbour::TrackerAnnounceResult> results;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (results.empty() && std::chrono::steady_clock::now() < deadline) {
        (void)poller->Poll(std::chrono::milliseconds(50));
        results = mgr.PopResults();
    }
    ASSERT_EQ(results.size(), 1U);
    ASSERT_TRUE(results[0].response.has_value()) << results[0].response.error().ToString();
    ASSERT_EQ(results[0].response->peers.size(), 1U);
    EXPECT_EQ(results[0].response->peers[0].port, 6882U);
}
