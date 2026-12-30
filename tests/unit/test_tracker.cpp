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

TEST(TrackerScrapeTest, MissingHashReturnsNotFoundAcrossFfi) {
    const auto result = harbour::ParseHttpScrapeResponse(AsBytes("d5:filesdee"), {});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, harbour::ErrorCode::NotFound);
}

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

    const std::array<std::byte, 4> raw{std::byte{0x12}, std::byte{0x34}, std::byte{0x41},
                                       std::byte{0xFF}};
    EXPECT_EQ(harbour::PercentEncodeBytes(raw), "%124A%ff");
}

TEST(HttpClientTest, ParsesChunkedHttpResponseAndAnnouncesAgainstLoopbackServer) {
    using namespace std::string_literals;
    const std::string body_bencode =
        "d8:intervali900e8:completei10e10:incompletei3e5:peers6:\x7f\x00\x00\x01\x1a\xe1"
        "e"s;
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
        if (!rec1 || !rec1->has_value() || (*rec1)->first < 16U)
            return;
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
        if (!rec2 || !rec2->has_value() || (*rec2)->first < 98U)
            return;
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
    const std::string body_bencode = "d8:intervali60e5:peers6:\x7f\x00\x00\x01\x1a\xe2"
                                     "e"s;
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
        {"http://127.0.0.1:1/dead"}, {std::format("http://127.0.0.1:{}/announce", ep->port)}};
    mgr.RegisterTorrent(7, tiers);
    mgr.RequestAnnounce(7, req);

    std::vector<harbour::TrackerAnnounceResult> results;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (results.size() < 2U && std::chrono::steady_clock::now() < deadline) {
        (void)poller->Poll(std::chrono::milliseconds(50));
        auto popped = mgr.PopResults();
        results.insert(results.end(), std::make_move_iterator(popped.begin()),
                       std::make_move_iterator(popped.end()));
    }
    ASSERT_EQ(results.size(), 2U);
    bool found_live = false;
    bool found_dead = false;
    for (const auto& r : results) {
        if (r.tracker_url == "http://127.0.0.1:1/dead") {
            EXPECT_FALSE(r.response.has_value());
            found_dead = true;
        } else {
            ASSERT_TRUE(r.response.has_value()) << r.response.error().ToString();
            ASSERT_EQ(r.response->peers.size(), 1U);
            EXPECT_EQ(r.response->peers[0].port, 6882U);
            found_live = true;
        }
    }
    EXPECT_TRUE(found_live);
    EXPECT_TRUE(found_dead);
}

TEST(TrackerManagerTest, PrivateTorrentRespectsBep12TierOrder) {
    auto l1 = harbour::NativeSocket::CreateTcp(false);
    auto l2 = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(l1.has_value() && l2.has_value());
    ASSERT_TRUE(l1->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(l2->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(l1->Listen(4).has_value() && l2->Listen(4).has_value());
    const auto ep1 = l1->LocalEndpoint();
    const auto ep2 = l2->LocalEndpoint();
    ASSERT_TRUE(ep1.has_value() && ep2.has_value());

    using namespace std::string_literals;
    const std::string body1 = "d8:intervali60e5:peers6:\x7f\x00\x00\x01\x1a\xe3"
                              "e"s;
    const std::string http1 =
        "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body1.size()) + "\r\n\r\n" + body1;
    std::atomic<bool> tier1_hit{false};

    std::jthread t1([&l1, &http1] {
        auto acc = l1->Accept();
        if (acc && acc->has_value()) {
            std::array<std::byte, 1024> req_buf{};
            (void)(*acc)->first.Recv(req_buf);
            (void)(*acc)->first.Send(AsBytes(http1));
        }
    });
    std::jthread t2([&l2, &tier1_hit](std::stop_token st) {
        while (!st.stop_requested()) {
            auto acc = l2->Accept();
            if (acc && acc->has_value()) {
                tier1_hit.store(true);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    harbour::TrackerManager mgr([&poller] { poller->WakeUp(); });
    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0x77});
    req.peer_id.fill(std::byte{0x88});
    req.port = 51413;

    const std::vector<std::vector<std::string>> tiers{
        {std::format("http://127.0.0.1:{}/announce", ep1->port)},
        {std::format("http://127.0.0.1:{}/announce", ep2->port)}};
    mgr.RegisterTorrent(8, tiers, /*is_private=*/true);
    mgr.RequestAnnounce(8, req);

    std::vector<harbour::TrackerAnnounceResult> results;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (results.empty() && std::chrono::steady_clock::now() < deadline) {
        (void)poller->Poll(std::chrono::milliseconds(50));
        auto popped = mgr.PopResults();
        results.insert(results.end(), std::make_move_iterator(popped.begin()),
                       std::make_move_iterator(popped.end()));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    t2.request_stop();
    (void)l2->Close();

    ASSERT_EQ(results.size(), 1U);
    ASSERT_TRUE(results[0].response.has_value());
    EXPECT_EQ(results[0].response->peers[0].port, 6883U);
    EXPECT_FALSE(tier1_hit.load());
}

TEST(UdpTrackerTest, ParsesIpv6AnnounceResponse) {
    std::array<std::byte, 20 + 18> pkt{};
    pkt[3] = std::byte{1};    // action = announce
    pkt[7] = std::byte{0x42}; // tx_id = 0x42
    pkt[11] = std::byte{60};  // interval = 60
    pkt[15] = std::byte{1};   // leechers = 1
    pkt[19] = std::byte{3};   // seeders = 3
    // ::1 port 6881 (0x1AE1)
    pkt[20 + 15] = std::byte{1};
    pkt[20 + 16] = std::byte{0x1A};
    pkt[20 + 17] = std::byte{0xE1};

    const auto resp = harbour::UdpTrackerCodec::ParseAnnounceResponse(pkt, 0x42U, /*ipv6=*/true);
    ASSERT_TRUE(resp.has_value());
    ASSERT_EQ(resp->peers.size(), 1U);
    EXPECT_TRUE(resp->peers[0].ip.IsV6());
    EXPECT_EQ(resp->peers[0].port, 6881U);
}

TEST(TrackerScrapeTest, DerivesBep48HttpScrapeUrl) {
    EXPECT_EQ(harbour::DeriveHttpScrapeUrl("http://tracker.example/announce"),
              std::optional<std::string>("http://tracker.example/scrape"));
    EXPECT_EQ(harbour::DeriveHttpScrapeUrl("https://tracker.example:8443/a/announce?passkey=xyz"),
              std::optional<std::string>("https://tracker.example:8443/a/scrape?passkey=xyz"));
    EXPECT_EQ(harbour::DeriveHttpScrapeUrl("http://announce.example/tracker"), std::nullopt);
    EXPECT_EQ(harbour::DeriveHttpScrapeUrl("http://tracker.example/php?x=/announce"), std::nullopt);
    EXPECT_EQ(harbour::DeriveHttpScrapeUrl("http://tracker.example"), std::nullopt);
}

TEST(TrackerScrapeTest, ParsesBep48HttpScrapeResponse) {
    harbour::InfoHash ih{};
    ih.fill(std::byte{0x42});
    const std::string ih_str(reinterpret_cast<const char*>(ih.data()), ih.size());

    const std::string body =
        "d5:filesd20:" + ih_str + "d8:completei17e10:downloadedi99e10:incompletei4eeee";
    const auto stats = harbour::ParseHttpScrapeResponse(AsBytes(body), ih);
    ASSERT_TRUE(stats.has_value()) << stats.error().message;
    EXPECT_EQ(stats->seeders, 17U);
    EXPECT_EQ(stats->completed, 99U);
    EXPECT_EQ(stats->leechers, 4U);
}

TEST(TrackerScrapeTest, BuildsAndParsesUdpScrapePackets) {
    harbour::InfoHash ih{};
    ih.fill(std::byte{0x7A});
    const std::array<harbour::InfoHash, 1> hashes{ih};
    const auto req =
        harbour::UdpTrackerCodec::BuildScrapeRequest(0x0102030405060708ULL, 0xCAFEBABEU, hashes);
    ASSERT_EQ(req.size(), 36U);
    EXPECT_EQ(req[11], std::byte{2}); // action = 2

    std::array<std::byte, 20> resp{};
    resp[3] = std::byte{2}; // action = 2
    resp[4] = std::byte{0xCA};
    resp[5] = std::byte{0xFE};
    resp[6] = std::byte{0xBA};
    resp[7] = std::byte{0xBE};
    resp[11] = std::byte{12}; // seeders
    resp[15] = std::byte{55}; // completed
    resp[19] = std::byte{7};  // leechers

    const auto parsed = harbour::UdpTrackerCodec::ParseScrapeResponse(resp, 0xCAFEBABEU, 1U);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    ASSERT_EQ(parsed->size(), 1U);
    EXPECT_EQ((*parsed)[0].seeders, 12U);
    EXPECT_EQ((*parsed)[0].completed, 55U);
    EXPECT_EQ((*parsed)[0].leechers, 7U);

    // Mismatched tx_id and truncated packet must return ProtocolError
    const auto bad_tx = harbour::UdpTrackerCodec::ParseScrapeResponse(resp, 0x11111111U, 1U);
    ASSERT_FALSE(bad_tx.has_value());
    EXPECT_EQ(bad_tx.error().code, harbour::ErrorCode::ProtocolError);

    const auto truncated = harbour::UdpTrackerCodec::ParseScrapeResponse(
        std::span<const std::byte>(resp.data(), 10U), 0xCAFEBABEU, 1U);
    ASSERT_FALSE(truncated.has_value());
    EXPECT_EQ(truncated.error().code, harbour::ErrorCode::ProtocolError);
}

TEST(TrackerScrapeTest, RejectsUdpScrapeWhenStrictLeakGuardEnabled) {
    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());
    harbour::TrackerManager mgr([&poller] { poller->WakeUp(); });

    harbour::ProxySettings proxy{};
    proxy.enabled = true;
    proxy.type = harbour::ProxyType::Http;
    proxy.host = "127.0.0.1";
    proxy.port = 1080;
    proxy.strict_leak_guard = true;
    mgr.UpdateNetworkConfig(proxy, nullptr, false);

    harbour::InfoHash ih{};
    ih.fill(std::byte{0x33});
    mgr.RegisterTorrent(1, {{"udp://127.0.0.1:65534/announce"}});
    mgr.RequestScrape(1, ih, std::chrono::milliseconds(500));

    std::vector<harbour::TrackerScrapeResult> results;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (results.empty() && std::chrono::steady_clock::now() < dl) {
        (void)poller->Poll(std::chrono::milliseconds(20));
        auto popped = mgr.PopScrapeResults();
        results.insert(results.end(), std::make_move_iterator(popped.begin()),
                       std::make_move_iterator(popped.end()));
    }
    ASSERT_EQ(results.size(), 1U);
    ASSERT_FALSE(results[0].stats.has_value());
    EXPECT_EQ(results[0].stats.error().code, harbour::ErrorCode::Unsupported);
    EXPECT_EQ(results[0].stats.error().message, harbour::kUdpViaHttpProxySkipped);
}

TEST(TrackerScrapeTest, SkipsUdpAnnounceOverHttpProxyWithoutIo) {
    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());
    harbour::TrackerManager mgr([&poller] { poller->WakeUp(); });

    harbour::ProxySettings proxy{};
    proxy.enabled = true;
    proxy.type = harbour::ProxyType::Http;
    proxy.host = "127.0.0.1";
    proxy.port = 1080;
    proxy.strict_leak_guard = true;
    mgr.UpdateNetworkConfig(proxy, nullptr, false);

    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0x44});
    req.peer_id.fill(std::byte{0x55});
    req.port = 51413;
    mgr.RequestAnnounceUrl(2, "udp://192.0.2.1:6969/announce", req, std::chrono::milliseconds(500));

    std::vector<harbour::TrackerAnnounceResult> results;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (results.empty() && std::chrono::steady_clock::now() < dl) {
        (void)poller->Poll(std::chrono::milliseconds(20));
        auto popped = mgr.PopResults();
        results.insert(results.end(), std::make_move_iterator(popped.begin()),
                       std::make_move_iterator(popped.end()));
    }
    ASSERT_EQ(results.size(), 1U);
    ASSERT_FALSE(results[0].response.has_value());
    EXPECT_EQ(results[0].response.error().code, harbour::ErrorCode::Unsupported);
    EXPECT_EQ(results[0].response.error().message, harbour::kUdpViaHttpProxySkipped);
}

TEST(TrackerBep7Test, EncodesIpv6HintAndFormatsIpv6HttpHostHeader) {
    harbour::TrackerAnnounceRequest req{};
    req.info_hash.fill(std::byte{0x11});
    req.peer_id.fill(std::byte{0x22});
    req.port = 51413;
    req.ipv6_hint = "2001:db8::1";
    const std::string url =
        harbour::BuildHttpAnnounceUrl("http://tracker.example.com:6969/announce", req);
    EXPECT_NE(url.find("&ipv6=2001%3adb8%3a%3a1"), std::string::npos);

    auto listener = harbour::NativeSocket::CreateTcp(true);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(2).has_value());
    const auto ep = listener->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    std::string received_req;
    std::jthread srv([&] {
        auto acc = listener->Accept();
        if (acc && acc->has_value()) {
            std::array<std::byte, 2048> buf{};
            auto r = (*acc)->first.Recv(buf);
            if (r && r->bytes > 0U) {
                received_req.assign(reinterpret_cast<const char*>(buf.data()), r->bytes);
            }
            const std::string body = "d8:intervali60e5:peers0:e";
            const std::string resp =
                std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n{}", body.size(), body);
            (void)(*acc)->first.Send(AsBytes(resp));
        }
    });

    auto http = harbour::HttpClient::Get(std::format("http://[::1]:{}/announce", ep->port),
                                         std::chrono::seconds(3));
    ASSERT_TRUE(http.has_value()) << http.error().message;
    EXPECT_NE(received_req.find(std::format("Host: [::1]:{}\r\n", ep->port)), std::string::npos);
}
