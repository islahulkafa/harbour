#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "net/socks5.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "session/session.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/udp_tracker.hpp"

namespace {

std::vector<std::byte> MakeDeterministicBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 59U + (i >> 4U)) & 0xFFU);
    }
    return out;
}

std::vector<std::byte> ReadFileAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

std::vector<std::byte> BuildSingleFileTorrent(const std::string& name,
                                              std::span<const std::byte> data,
                                              const std::string& announce_url) {
    constexpr std::uint32_t kPieceLen = 32768U;
    std::string pieces;
    for (std::size_t off = 0; off < data.size(); off += kPieceLen) {
        const std::size_t len = std::min<std::size_t>(kPieceLen, data.size() - off);
        const auto d = harbour::Sha1Digest(data.subspan(off, len));
        pieces.append(reinterpret_cast<const char*>(d.data()), d.size());
    }
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{name});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(data.size())});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(kPieceLen)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces)});

    harbour::BencodeDict root;
    root.emplace("announce", harbour::BencodeValue{announce_url});
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
}

struct LoopbackTracker {
    harbour::NativeSocket sock;
    std::uint16_t port{0};
    std::atomic<bool> stop{false};
    std::jthread thread;
};

void ReplyToTrackerRequest(harbour::NativeSocket& client, std::span<const std::byte> response,
                           std::stop_token stop) {
    using namespace std::chrono_literals;
    if (!client.SetNonBlocking(true)) {
        return;
    }
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    const auto can_continue = [&] {
        return !stop.stop_requested() && std::chrono::steady_clock::now() < deadline;
    };
    std::array<char, 4096> request{};
    std::size_t used = 0;
    while (used < request.size() && can_continue()) {
        const auto received = client.Recv(std::as_writable_bytes(std::span(request).subspan(used)));
        if (!received || received->closed) {
            return;
        }
        if (received->would_block) {
            std::this_thread::sleep_for(2ms);
            continue;
        }
        used += received->bytes;
        if (!std::string_view(request.data(), used).contains("\r\n\r\n")) {
            continue;
        }
        while (!response.empty() && can_continue()) {
            const auto sent = client.Send(response);
            if (!sent || sent->closed) {
                return;
            }
            response = response.subspan(sent->bytes);
            if (sent->would_block) {
                std::this_thread::sleep_for(2ms);
            }
        }
        return;
    }
}

std::unique_ptr<LoopbackTracker> StartLoopbackTracker(std::uint16_t peer_port) {
    auto t = std::make_unique<LoopbackTracker>();
    auto s = harbour::NativeSocket::CreateTcp(false);
    if (!s || !s->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}) || !s->Listen(16)) {
        return nullptr;
    }
    const auto ep = s->LocalEndpoint();
    if (!ep)
        return nullptr;
    (void)s->SetNonBlocking(true);
    t->sock = std::move(*s);
    t->port = ep->port;
    t->thread = std::jthread([ptr = t.get(), peer_port](std::stop_token st) {
        while (!st.stop_requested() && !ptr->stop.load()) {
            auto acc = ptr->sock.Accept();
            if (acc && acc->has_value()) {
                std::string compact_peer(6, '\0');
                compact_peer[0] = 127;
                compact_peer[1] = 0;
                compact_peer[2] = 0;
                compact_peer[3] = 1;
                compact_peer[4] = static_cast<char>((peer_port >> 8U) & 0xFFU);
                compact_peer[5] = static_cast<char>(peer_port & 0xFFU);

                harbour::BencodeDict resp;
                resp.emplace("interval", harbour::BencodeValue{std::int64_t{30}});
                resp.emplace("complete", harbour::BencodeValue{std::int64_t{1}});
                resp.emplace("incomplete", harbour::BencodeValue{std::int64_t{1}});
                resp.emplace("peers", harbour::BencodeValue{compact_peer});
                const auto body = harbour::EncodeBencode(harbour::BencodeValue{std::move(resp)});
                const std::string hdr = std::format(
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    body.size());
                const auto head = std::as_bytes(std::span(hdr));
                std::vector<std::byte> response(head.begin(), head.end());
                response.insert(response.end(), body.begin(), body.end());
                ReplyToTrackerRequest((*acc)->first, response, st);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    });
    return t;
}

std::string DescribeTransfer(const harbour::SessionSnapshot& snapshot) {
    if (snapshot.torrents.empty()) {
        return "No torrent in session snapshot";
    }
    const auto& torrent = snapshot.torrents.front();
    std::string details = std::format("State: {}; connected peers: {}; verified: {}/{}; error: {}",
                                      static_cast<int>(torrent.state), torrent.connected_peers,
                                      torrent.verified_bytes, torrent.wanted_bytes,
                                      torrent.error_message);
    for (const auto& tracker : torrent.trackers) {
        details += std::format("\nTracker {}: {}", tracker.url, tracker.status);
    }
    return details;
}

bool WaitUntilSeeding(harbour::Session& session, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

} // namespace

TEST(LoopbackTrackerTest, WaitsForCompleteRequestHeaders) {
    auto tracker = StartLoopbackTracker(51413U);
    ASSERT_NE(tracker, nullptr);
    auto client = harbour::NativeSocket::CreateTcp();
    ASSERT_TRUE(client);
    const auto connected = client->Connect({harbour::IpAddress::LoopbackV4(), tracker->port});
    ASSERT_TRUE(connected && *connected);

    constexpr std::string_view first = "GET /announce HTTP/1.1\r\nHost: 127.0.0.1\r\n";
    const auto sent = client->Send(std::as_bytes(std::span(first)));
    ASSERT_TRUE(sent);
    ASSERT_EQ(sent->bytes, first.size());
    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller);
    ASSERT_TRUE(poller->Add(client->NativeHandle(), harbour::PollEvents::Read));
    const auto premature = poller->Poll(std::chrono::milliseconds(250));
    ASSERT_TRUE(premature);
    ASSERT_TRUE(premature->empty()) << "Tracker replied before the HTTP header terminator";

    constexpr std::string_view last = "\r\n";
    const auto finished = client->Send(std::as_bytes(std::span(last)));
    ASSERT_TRUE(finished);
    ASSERT_EQ(finished->bytes, last.size());
    const auto ready = poller->Poll(std::chrono::seconds(2));
    ASSERT_TRUE(ready);
    ASSERT_FALSE(ready->empty());
    std::array<std::byte, 1> first_byte{};
    const auto reply = client->Recv(first_byte);
    ASSERT_TRUE(reply);
    ASSERT_EQ(reply->bytes, first_byte.size());
    EXPECT_EQ(first_byte[0], std::byte{'H'});
}

TEST(NetworkingPrivacyIntegrationTest, TransfersTorrentOverUtpOnly) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_utp_only_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeDeterministicBytes(180000U, 11);
    {
        std::ofstream out(seed_dir / "utp_payload.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::UtpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    auto tracker = StartLoopbackTracker(seeder.ListenPort());
    ASSERT_NE(tracker, nullptr);

    const auto torrent_bytes = BuildSingleFileTorrent(
        "utp_payload.bin", payload, std::format("http://127.0.0.1:{}/announce", tracker->port));
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(torrent_bytes, leech_dir).has_value());

    bool saw_utp_peer = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    bool completed = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty()) {
            for (const auto& p : snap->torrents[0].peers) {
                if (p.transport == harbour::TransportKind::Utp) {
                    saw_utp_peer = true;
                }
            }
            if (snap->torrents[0].state == harbour::TorrentState::Seeding) {
                completed = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(completed);
    EXPECT_TRUE(saw_utp_peer);

    leecher.Stop();
    seeder.Stop();
    tracker->stop.store(true);
    EXPECT_EQ(ReadFileAll(leech_dir / "utp_payload.bin"), payload);
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, FallsBackFromUtpToTcpAutomatically) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_utp_fallback_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeDeterministicBytes(96000U, 23);
    {
        std::ofstream out(seed_dir / "fallback.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    auto tracker = StartLoopbackTracker(seeder.ListenPort());
    ASSERT_NE(tracker, nullptr);

    const auto torrent_bytes = BuildSingleFileTorrent(
        "fallback.bin", payload, std::format("http://127.0.0.1:{}/announce", tracker->port));
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.transport_mode = harbour::TransportMode::PreferUtp;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(torrent_bytes, leech_dir).has_value());

    EXPECT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(20)));
    leecher.Stop();
    seeder.Stop();
    tracker->stop.store(true);
    EXPECT_EQ(ReadFileAll(leech_dir / "fallback.bin"), payload);
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, TransfersThroughSocks5ProxyWithLeakGuard) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_socks5_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeDeterministicBytes(96000U, 41);
    {
        std::ofstream out(seed_dir / "proxied.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    auto tracker = StartLoopbackTracker(seeder.ListenPort());
    ASSERT_NE(tracker, nullptr);

    // Lightweight bidirectional SOCKS5 relay on loopback
    auto proxy_listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(proxy_listener.has_value());
    ASSERT_TRUE(
        proxy_listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(proxy_listener->Listen(16).has_value());
    const auto proxy_ep = proxy_listener->LocalEndpoint();
    ASSERT_TRUE(proxy_ep.has_value());
    (void)proxy_listener->SetNonBlocking(true);

    std::atomic<bool> stop_proxy{false};
    const auto seed_port = seeder.ListenPort();
    std::atomic<unsigned> peer_connect_requests{0};
    std::atomic<unsigned> peer_connects{0};
    std::atomic<std::size_t> bytes_to_seed{0};
    std::atomic<std::size_t> bytes_from_seed{0};
    std::vector<std::jthread> relay_threads;
    std::jthread proxy_accept([&](std::stop_token st) {
        while (!st.stop_requested() && !stop_proxy.load()) {
            auto acc = proxy_listener->Accept();
            if (!acc || !acc->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            relay_threads.emplace_back(
                [client = std::move((*acc)->first), &stop_proxy, seed_port,
                 &peer_connect_requests, &peer_connects, &bytes_to_seed,
                 &bytes_from_seed](std::stop_token) mutable {
                    (void)client.SetNonBlocking(false);
                    auto recv_exact = [](harbour::NativeSocket& s, std::size_t n) {
                        std::vector<std::byte> out(n);
                        std::size_t got = 0;
                        while (got < n) {
                            auto r = s.Recv(std::span<std::byte>(out).subspan(got));
                            if (!r || r->bytes == 0U)
                                return std::vector<std::byte>{};
                            got += r->bytes;
                        }
                        return out;
                    };
                    const auto g = recv_exact(client, 2U);
                    if (g.size() != 2U)
                        return;
                    (void)recv_exact(client, std::to_integer<std::size_t>(g[1]));
                    const std::array<std::byte, 2> sel{std::byte{0x05}, std::byte{0x00}};
                    (void)client.Send(sel);

                    const auto req = recv_exact(client, 4U);
                    if (req.size() != 4U)
                        return;
                    std::string host;
                    const auto atyp = std::to_integer<std::uint8_t>(req[3]);
                    if (atyp == 0x01U) {
                        const auto ip4 = recv_exact(client, 4U);
                        if (ip4.size() != 4U)
                            return;
                        host = std::format("{}.{}.{}.{}", std::to_integer<unsigned>(ip4[0]),
                                           std::to_integer<unsigned>(ip4[1]),
                                           std::to_integer<unsigned>(ip4[2]),
                                           std::to_integer<unsigned>(ip4[3]));
                    } else if (atyp == 0x03U) {
                        const auto dlen = recv_exact(client, 1U);
                        if (dlen.size() != 1U)
                            return;
                        const auto dom = recv_exact(client, std::to_integer<std::size_t>(dlen[0]));
                        host.assign(reinterpret_cast<const char*>(dom.data()), dom.size());
                    } else {
                        return;
                    }
                    const auto port_bytes = recv_exact(client, 2U);
                    if (port_bytes.size() != 2U)
                        return;
                    const auto dst_port = static_cast<std::uint16_t>(
                        (std::to_integer<std::uint16_t>(port_bytes[0]) << 8U) |
                        std::to_integer<std::uint16_t>(port_bytes[1]));

                    const bool is_seed = dst_port == seed_port;
                    if (is_seed) {
                        ++peer_connect_requests;
                    }
                    auto eps = harbour::ResolveHost(host, dst_port);
                    if (!eps || eps->empty())
                        return;
                    auto upstream = harbour::NativeSocket::CreateTcp(false);
                    if (!upstream || !upstream->Connect((*eps)[0]))
                        return;

                    if (is_seed) {
                        ++peer_connects;
                    }
                    const std::array<std::byte, 10> rep{
                        std::byte{0x05}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
                        std::byte{127},  std::byte{0},    std::byte{0},    std::byte{1},
                        std::byte{0},    std::byte{0}};
                    (void)client.Send(rep);

                    (void)client.SetNonBlocking(true);
                    (void)upstream->SetNonBlocking(true);
                    auto poller = harbour::Poller::Create();
                    if (!poller)
                        return;
                    (void)poller->Add(client.NativeHandle(), harbour::PollEvents::Read);
                    (void)poller->Add(upstream->NativeHandle(), harbour::PollEvents::Read);
                    std::array<std::byte, 16384> buf{};
                    while (!stop_proxy.load()) {
                        auto evs = poller->Poll(std::chrono::milliseconds(50));
                        if (!evs)
                            break;
                        bool done = false;
                        for (const auto& ev : *evs) {
                            auto& src = (ev.handle == client.NativeHandle()) ? client : *upstream;
                            auto& dst = (ev.handle == client.NativeHandle()) ? *upstream : client;
                            auto r = src.Recv(buf);
                            if (!r || r->closed) {
                                done = true;
                                break;
                            }
                            std::size_t off = 0;
                            while (off < r->bytes) {
                                auto w = dst.Send(
                                    std::span<const std::byte>(buf.data() + off, r->bytes - off));
                                if (!w) {
                                    done = true;
                                    break;
                                }
                                off += w->bytes;
                                if (is_seed) {
                                    auto& counter = ev.handle == client.NativeHandle()
                                                        ? bytes_to_seed : bytes_from_seed;
                                    counter.fetch_add(w->bytes, std::memory_order_relaxed);
                                }
                                if (w->would_block) {
                                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                                }
                            }
                        }
                        if (done)
                            break;
                    }
                });
        }
    });

    const auto torrent_bytes = BuildSingleFileTorrent(
        "proxied.bin", payload, std::format("http://127.0.0.1:{}/announce", tracker->port));
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.listen_port = 0;
    leech_cfg.enable_dht = true;
    leech_cfg.enable_lsd = true;
    leech_cfg.enable_port_mapping = false;
    leech_cfg.encryption = harbour::EncryptionPolicy::Disable;
    leech_cfg.proxy.enabled = true;
    leech_cfg.proxy.host = "127.0.0.1";
    leech_cfg.proxy.port = proxy_ep->port;
    leech_cfg.proxy.strict_leak_guard = true;

    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(torrent_bytes, leech_dir).has_value());

    bool saw_socks5_peer = false;
    bool completed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        EXPECT_TRUE(snap->proxy_active);
        EXPECT_EQ(snap->dht_nodes, 0U);
        if (!snap->torrents.empty()) {
            for (const auto& p : snap->torrents[0].peers) {
                if (p.transport == harbour::TransportKind::Socks5Tcp) {
                    saw_socks5_peer = true;
                }
            }
            if (snap->torrents[0].state == harbour::TorrentState::Seeding) {
                completed = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(completed) << DescribeTransfer(*leecher.GetSnapshot())
                           << "\nSOCKS5 peer CONNECT requests: " << peer_connect_requests.load()
                           << "; upstream connects: " << peer_connects.load()
                           << "; bytes to/from seeder: " << bytes_to_seed.load() << '/'
                           << bytes_from_seed.load();
    EXPECT_TRUE(saw_socks5_peer);

    leecher.Stop();
    seeder.Stop();
    stop_proxy.store(true);
    tracker->stop.store(true);
    EXPECT_EQ(ReadFileAll(leech_dir / "proxied.bin"), payload);
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, IpBlocklistRejectsLoopbackPeer) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_ipfilter_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto filter_path = root / "blocklist.p2p";
    {
        std::ofstream fout(filter_path, std::ios::binary);
        fout << "Localhost:127.0.0.1-127.0.0.1\n";
    }

    const auto payload = MakeDeterministicBytes(32768U, 7);
    {
        std::ofstream out(seed_dir / "blocked.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.ip_filter.enabled = true;
    seed_cfg.ip_filter.file_path = filter_path;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    auto tracker = StartLoopbackTracker(seeder.ListenPort());
    ASSERT_NE(tracker, nullptr);

    const auto torrent_bytes = BuildSingleFileTorrent(
        "blocked.bin", payload, std::format("http://127.0.0.1:{}/announce", tracker->port));
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.listen_port = 0;
    leech_cfg.enable_dht = false;
    leech_cfg.enable_lsd = false;
    leech_cfg.enable_port_mapping = false;
    leech_cfg.transport_mode = harbour::TransportMode::TcpOnly;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(torrent_bytes, leech_dir).has_value());

    bool saw_blocked = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = seeder.GetSnapshot();
        const auto lsnap = leecher.GetSnapshot();
        if (snap->ip_filter_blocked_count > 0U && snap->ip_filter_rules == 1U &&
            !lsnap->torrents.empty()) {
            saw_blocked = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(saw_blocked);
    const auto leech_snap = leecher.GetSnapshot();
    ASSERT_FALSE(leech_snap->torrents.empty());
    EXPECT_NE(leech_snap->torrents[0].state, harbour::TorrentState::Seeding);

    leecher.Stop();
    seeder.Stop();
    tracker->stop.store(true);
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, TransfersTorrentOverIpv6Loopback) {
    auto probe_v6 = harbour::NativeSocket::CreateTcp(true);
    if (!probe_v6 ||
        !probe_v6->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 0}).has_value()) {
        GTEST_SKIP() << "IPv6 loopback not available on this host";
    }
    probe_v6->Close();

    const auto root = std::filesystem::temp_directory_path() / "harbour_ipv6_integ";
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeDeterministicBytes(96000U, 73);
    {
        std::ofstream out(seed_dir / "v6_file.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());

    const auto torrent_bytes = BuildSingleFileTorrent("v6_file.bin", payload, {});
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.listen_port = 0;
    leech_cfg.enable_dht = false;
    leech_cfg.enable_lsd = false;
    leech_cfg.enable_port_mapping = false;
    leech_cfg.encryption = harbour::EncryptionPolicy::Disable;
    leech_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    auto lid = leecher.AddTorrentBytes(torrent_bytes, leech_dir);
    ASSERT_TRUE(lid.has_value());
    leecher.AddTorrentPeer(
        *lid, harbour::Endpoint{harbour::IpAddress::LoopbackV6(), seeder.ListenPort()});

    ASSERT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(10)));

    leecher.Stop();
    seeder.Stop();
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, UtpHolepunchThreePeerRelayAndConnect) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_holepunch_3peer_integ";
    const auto relay_dir = root / "relay";
    const auto target_dir = root / "target";
    const auto init_dir = root / "initiator";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(relay_dir);
    std::filesystem::create_directories(target_dir);
    std::filesystem::create_directories(init_dir);

    const auto payload = MakeDeterministicBytes(131072U, 41);
    {
        std::ofstream out(target_dir / "hp_payload.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings base_cfg;
    base_cfg.listen_port = 0;
    base_cfg.enable_dht = false;
    base_cfg.enable_lsd = false;
    base_cfg.enable_pex = false;
    base_cfg.enable_port_mapping = false;
    base_cfg.encryption = harbour::EncryptionPolicy::Disable;
    base_cfg.transport_mode = harbour::TransportMode::UtpOnly;

    auto relay_cfg = base_cfg;
    relay_cfg.download_dir = relay_dir;
    auto target_cfg = base_cfg;
    target_cfg.download_dir = target_dir;
    auto init_cfg = base_cfg;
    init_cfg.download_dir = init_dir;

    harbour::Session relay(relay_cfg);
    harbour::Session target(target_cfg);
    harbour::Session initiator(init_cfg);
    ASSERT_TRUE(relay.Start().has_value());
    ASSERT_TRUE(target.Start().has_value());
    ASSERT_TRUE(initiator.Start().has_value());

    const auto torrent_bytes = BuildSingleFileTorrent("hp_payload.bin", payload, {});
    const auto relay_id =
        relay.AddTorrentBytes(torrent_bytes, relay_dir, {harbour::FilePriority::Skip});
    const auto target_id = target.AddTorrentBytes(torrent_bytes, target_dir);
    const auto init_id = initiator.AddTorrentBytes(torrent_bytes, init_dir);
    ASSERT_TRUE(relay_id.has_value());
    ASSERT_TRUE(target_id.has_value());
    ASSERT_TRUE(init_id.has_value());
    ASSERT_TRUE(WaitUntilSeeding(target, std::chrono::seconds(10)));

    const harbour::Endpoint relay_ep{harbour::IpAddress::LoopbackV4(), relay.ListenPort()};
    const harbour::Endpoint target_ep{harbour::IpAddress::LoopbackV4(), target.ListenPort()};

    // Both Target and Initiator connect ONLY to Relay (never directly to each other)
    target.AddTorrentPeer(*target_id, relay_ep);
    initiator.AddTorrentPeer(*init_id, relay_ep);

    // Wait until Relay has both peers and Initiator sees Relay's extended handshake
    const auto peer_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool ready = false;
    while (std::chrono::steady_clock::now() < peer_deadline) {
        const auto rsnap = relay.GetSnapshot();
        const auto isnap = initiator.GetSnapshot();
        const bool relay_ok = !rsnap->torrents.empty() && rsnap->torrents[0].peers.size() >= 2U;
        const bool init_ok = !isnap->torrents.empty() && !isnap->torrents[0].peers.empty() &&
                             !isnap->torrents[0].peers[0].client.empty();
        if (relay_ok && init_ok) {
            ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(ready);

    // Initiator asks Relay for Rendezvous with Target -> Relay sends Connect to both ->
    // Initiator & Target connect directly over uTP and transfer payload (Relay skipped all files)
    bool saw_relay_log = false;
    const auto hp_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < hp_deadline && !saw_relay_log) {
        initiator.RequestHolepunch(*init_id, relay_ep, target_ep);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto rsnap = relay.GetSnapshot();
        if (rsnap->log_entries != nullptr) {
            for (const auto& entry : *rsnap->log_entries) {
                if (entry.message.find("ut_holepunch relay:") != std::string::npos) {
                    saw_relay_log = true;
                    break;
                }
            }
        }
    }
    EXPECT_TRUE(saw_relay_log);

    ASSERT_TRUE(WaitUntilSeeding(initiator, std::chrono::seconds(15)));
    EXPECT_EQ(ReadFileAll(init_dir / "hp_payload.bin"), payload);

    initiator.Stop();
    target.Stop();
    relay.Stop();
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, UtpHolepunchDisabledUnderLeakGuardAndTcpOnly) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_holepunch_guard_integ";
    const auto s1_dir = root / "s1";
    const auto s2_dir = root / "s2";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(s1_dir);
    std::filesystem::create_directories(s2_dir);

    const auto payload = MakeDeterministicBytes(32768U, 19);
    {
        std::ofstream out(s1_dir / "guard.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings tcp_cfg;
    tcp_cfg.download_dir = s1_dir;
    tcp_cfg.listen_port = 0;
    tcp_cfg.enable_dht = false;
    tcp_cfg.enable_lsd = false;
    tcp_cfg.enable_pex = false;
    tcp_cfg.enable_port_mapping = false;
    tcp_cfg.encryption = harbour::EncryptionPolicy::Disable;
    tcp_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session s1(tcp_cfg);
    ASSERT_TRUE(s1.Start().has_value());

    const auto torrent_bytes = BuildSingleFileTorrent("guard.bin", payload, {});
    const auto id1 = s1.AddTorrentBytes(torrent_bytes, s1_dir);
    ASSERT_TRUE(id1.has_value());

    harbour::SessionSettings tcp_cfg2 = tcp_cfg;
    tcp_cfg2.download_dir = s2_dir;
    harbour::Session s2(tcp_cfg2);
    ASSERT_TRUE(s2.Start().has_value());
    const auto id2 = s2.AddTorrentBytes(torrent_bytes, s2_dir);
    ASSERT_TRUE(id2.has_value());

    const harbour::Endpoint s1_ep{harbour::IpAddress::LoopbackV4(), s1.ListenPort()};
    s2.AddTorrentPeer(*id2, s1_ep);
    ASSERT_TRUE(WaitUntilSeeding(s2, std::chrono::seconds(10)));

    // RequestHolepunch under TcpOnly must be ignored and log zero holepunch events
    s2.RequestHolepunch(*id2, s1_ep, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 55555});
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    const auto snap2 = s2.GetSnapshot();
    ASSERT_NE(snap2->log_entries, nullptr);
    for (const auto& entry : *snap2->log_entries) {
        EXPECT_EQ(entry.message.find("ut_holepunch"), std::string::npos);
    }

    s2.Stop();
    s1.Stop();
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, TransfersAndBansPeerOverIpv6LoopbackWithCompactPeers6) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_it_ipv6_swarm_ban";
    std::filesystem::remove_all(root);
    const auto seed_dir = root / "seed";
    const auto leech_dir = root / "leech";
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakeDeterministicBytes(128ULL * 1024ULL, 0x37U);
    {
        std::ofstream out(seed_dir / "v6.bin", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    seed_cfg.transport_mode = harbour::TransportMode::TcpOnly;

    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());

    auto tr_sock = harbour::NativeSocket::CreateTcp(true);
    ASSERT_TRUE(tr_sock.has_value());
    ASSERT_TRUE(tr_sock->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 0}).has_value());
    ASSERT_TRUE(tr_sock->Listen(8).has_value());
    const auto tr_ep = tr_sock->LocalEndpoint();
    ASSERT_TRUE(tr_ep.has_value());
    ASSERT_TRUE(tr_sock->SetNonBlocking(true).has_value());

    std::string peers6(18, '\0');
    const auto v6_lo = harbour::IpAddress::LoopbackV6().AsV6();
    std::memcpy(peers6.data(), v6_lo.data(), 16U);
    const std::uint16_t sp = seeder.ListenPort();
    peers6[16] = static_cast<char>((sp >> 8U) & 0xFFU);
    peers6[17] = static_cast<char>(sp & 0xFFU);

    std::atomic<bool> stop_tr{false};
    std::jthread tr_thread([&](std::stop_token st) {
        while (!st.stop_requested() && !stop_tr.load()) {
            auto acc = tr_sock->Accept();
            if (!acc || !acc->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            const std::string body = "d8:intervali60e6:peers618:" + peers6 + "e";
            const std::string resp = std::format(
                "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.size(),
                body);
            ReplyToTrackerRequest((*acc)->first, std::as_bytes(std::span(resp)), st);
        }
    });

    const auto torrent_bytes = BuildSingleFileTorrent(
        "v6.bin", payload, std::format("http://[::1]:{}/announce", tr_ep->port));
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings leech_cfg = seed_cfg;
    leech_cfg.download_dir = leech_dir;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddTorrentBytes(torrent_bytes, leech_dir).has_value());

    bool saw_v6_peer_in_snapshot = false;
    bool completed = false;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < dl) {
        const auto snap = leecher.GetSnapshot();
        if (snap->global_stats.ipv6_peers > 0U && !snap->torrents.empty()) {
            for (const auto& p : snap->torrents[0].peers) {
                if (p.is_ipv6 && p.address.starts_with("[::1]:")) {
                    saw_v6_peer_in_snapshot = true;
                }
            }
        }
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(completed) << DescribeTransfer(*leecher.GetSnapshot());
    EXPECT_TRUE(saw_v6_peer_in_snapshot);
    EXPECT_EQ(ReadFileAll(leech_dir / "v6.bin"), payload);

    seeder.BanPeerIp("::1");
    const auto ban_dl = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool banned = false;
    while (std::chrono::steady_clock::now() < ban_dl) {
        const auto snap = seeder.GetSnapshot();
        if (snap->banned_peer_count == 1U && !snap->torrents.empty() &&
            snap->torrents[0].peers.empty()) {
            banned = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(banned);

    leecher.Stop();
    seeder.Stop();
    stop_tr.store(true);
    std::filesystem::remove_all(root);
}

TEST(NetworkingPrivacyIntegrationTest, PerformsIpv6LoopbackDhtLookupAndAnnounce) {
    harbour::InfoHash target{};
    target.fill(std::byte{0x7E});

    std::vector<harbour::Endpoint> discovered;
    auto node_a = harbour::DhtNode::Create(
        harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 0},
        [&](const harbour::InfoHash&, std::span<const harbour::Endpoint>) {});
    ASSERT_TRUE(node_a.has_value());

    auto node_b = harbour::DhtNode::Create(
        harbour::Endpoint{harbour::IpAddress::LoopbackV6(), 0},
        [&](const harbour::InfoHash& h, std::span<const harbour::Endpoint> eps) {
            if (h == target) {
                discovered.insert(discovered.end(), eps.begin(), eps.end());
            }
        });
    ASSERT_TRUE(node_b.has_value());

    const std::array<harbour::Endpoint, 1> seeds{(*node_a)->LocalEndpoint()};
    (*node_b)->BootstrapFrom(seeds);

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());
    ASSERT_TRUE(poller->Add((*node_a)->NativeHandle(), harbour::PollEvents::Read));
    ASSERT_TRUE(poller->Add((*node_b)->NativeHandle(), harbour::PollEvents::Read));

    const auto pump = [&](std::chrono::milliseconds dur) {
        const auto end = std::chrono::steady_clock::now() + dur;
        while (std::chrono::steady_clock::now() < end) {
            auto evs = poller->Poll(std::chrono::milliseconds(15));
            if (evs.has_value()) {
                for (const auto& ev : *evs) {
                    if (ev.handle == (*node_a)->NativeHandle()) {
                        (*node_a)->OnReadable();
                    } else if (ev.handle == (*node_b)->NativeHandle()) {
                        (*node_b)->OnReadable();
                    }
                }
            }
            const auto now = std::chrono::steady_clock::now();
            (*node_a)->OnTick(now);
            (*node_b)->OnTick(now);
        }
    };

    pump(std::chrono::milliseconds(250));
    EXPECT_GE((*node_b)->RoutingTableSize(), 1U);

    (*node_b)->StartGetPeersLookup(target, 51413, true);
    pump(std::chrono::milliseconds(250));

    discovered.clear();
    (*node_b)->StartGetPeersLookup(target, 0, false);
    pump(std::chrono::milliseconds(250));

    ASSERT_FALSE(discovered.empty());
    EXPECT_EQ(discovered[0].ip, harbour::IpAddress::LoopbackV6());
    EXPECT_EQ(discovered[0].port, 51413U);
}

TEST(NetworkingPrivacyIntegrationTest, UdpTrackerThroughSocks5UdpAssociate) {
    auto tracker_udp = harbour::NativeSocket::CreateUdp(false);
    ASSERT_TRUE(tracker_udp.has_value());
    ASSERT_TRUE(
        tracker_udp->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    const auto tracker_ep = tracker_udp->LocalEndpoint();
    ASSERT_TRUE(tracker_ep.has_value());

    auto proxy_tcp = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(proxy_tcp.has_value());
    ASSERT_TRUE(
        proxy_tcp->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(proxy_tcp->Listen(2).has_value());
    const auto proxy_tcp_ep = proxy_tcp->LocalEndpoint();
    ASSERT_TRUE(proxy_tcp_ep.has_value());

    auto relay_udp = harbour::NativeSocket::CreateUdp(false);
    ASSERT_TRUE(relay_udp.has_value());
    ASSERT_TRUE(
        relay_udp->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    const auto relay_ep = relay_udp->LocalEndpoint();
    ASSERT_TRUE(relay_ep.has_value());

    std::atomic<bool> stop{false};
    std::jthread tracker_thread([&](std::stop_token) {
        (void)tracker_udp->SetNonBlocking(true);
        while (!stop.load()) {
            std::array<std::byte, 1024> buf{};
            auto rec = tracker_udp->RecvFrom(buf);
            if (!rec || !rec->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            const std::size_t n = (*rec)->first;
            const auto from = (*rec)->second;
            if (n >= 16U && buf[11] == std::byte{0x00}) {
                std::array<std::byte, 16> resp{};
                resp[3] = std::byte{0x00};
                std::memcpy(resp.data() + 4, buf.data() + 12, 4);
                resp[15] = std::byte{0x42};
                (void)tracker_udp->SendTo(resp, from);
            } else if (n >= 98U && buf[11] == std::byte{0x01}) {
                std::array<std::byte, 26> resp{};
                resp[3] = std::byte{0x01};
                std::memcpy(resp.data() + 4, buf.data() + 12, 4);
                resp[11] = std::byte{60};
                resp[15] = std::byte{1};
                resp[19] = std::byte{2};
                resp[20] = std::byte{127};
                resp[23] = std::byte{1};
                resp[24] = std::byte{0x1A};
                resp[25] = std::byte{0xE1};
                (void)tracker_udp->SendTo(resp, from);
            }
        }
    });

    std::jthread proxy_thread([&](std::stop_token) {
        auto acc = proxy_tcp->Accept();
        if (!acc || !acc->has_value())
            return;
        harbour::NativeSocket ctrl = std::move((*acc)->first);
        std::array<std::byte, 16> g{};
        if (!ctrl.Recv(g))
            return;
        const std::array<std::byte, 2> sel{std::byte{0x05}, std::byte{0x00}};
        (void)ctrl.Send(sel);
        std::array<std::byte, 32> req{};
        if (!ctrl.Recv(req))
            return;
        const std::array<std::byte, 10> rep{std::byte{0x05},
                                            std::byte{0x00},
                                            std::byte{0x00},
                                            std::byte{0x01},
                                            std::byte{127},
                                            std::byte{0},
                                            std::byte{0},
                                            std::byte{1},
                                            static_cast<std::byte>((relay_ep->port >> 8U) & 0xFFU),
                                            static_cast<std::byte>(relay_ep->port & 0xFFU)};
        (void)ctrl.Send(rep);

        (void)relay_udp->SetNonBlocking(true);
        std::optional<harbour::Endpoint> client_ep;
        while (!stop.load()) {
            std::array<std::byte, 2048> buf{};
            auto rec = relay_udp->RecvFrom(buf);
            if (!rec || !rec->has_value()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            const std::size_t n = (*rec)->first;
            const auto from = (*rec)->second;
            if (from != *tracker_ep) {
                client_ep = from;
                auto unwrapped =
                    harbour::ParseSocks5UdpDatagram(std::span<const std::byte>(buf.data(), n));
                if (unwrapped.has_value()) {
                    (void)relay_udp->SendTo(unwrapped->second, unwrapped->first);
                }
            } else if (client_ep.has_value()) {
                auto wrapped = harbour::EncodeSocks5UdpDatagram(
                    from, std::span<const std::byte>(buf.data(), n));
                if (wrapped.has_value()) {
                    (void)relay_udp->SendTo(*wrapped, *client_ep);
                }
            }
        }
    });

    harbour::ProxySettings proxy{};
    proxy.enabled = true;
    proxy.type = harbour::ProxyType::Socks5;
    proxy.host = "127.0.0.1";
    proxy.port = proxy_tcp_ep->port;
    proxy.strict_leak_guard = true;

    harbour::TrackerAnnounceRequest req{};
    req.port = 51413;
    const std::string url = std::format("udp://127.0.0.1:{}/announce", tracker_ep->port);
    auto res =
        harbour::AnnounceUdpTracker(url, req, std::chrono::milliseconds(3000), nullptr, &proxy);
    stop.store(true);
    ASSERT_TRUE(res.has_value()) << (res.has_value() ? "" : res.error().message);
    EXPECT_EQ(res->interval_sec, 60U);
    ASSERT_EQ(res->peers.size(), 1U);
    EXPECT_EQ(res->peers[0].ip, harbour::IpAddress::LoopbackV4());
    EXPECT_EQ(res->peers[0].port, 6881U);
}
