#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "platform/endpoint.hpp"
#include "platform/file.hpp"
#include "platform/network_interface.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "platform/thread_pool.hpp"

namespace {

std::filesystem::path UniqueTempFile(std::string_view name) {
    const auto dir = std::filesystem::temp_directory_path() / "harbour_platform_tests";
    std::filesystem::create_directories(dir);
    return dir / name;
}

} // namespace

TEST(PlatformSocketTest, LoopbackTcpAndPollerWakeup) {
    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->SetNonBlocking(true).has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    ASSERT_TRUE(listener->Listen(8).has_value());

    const auto listen_ep = listener->LocalEndpoint();
    ASSERT_TRUE(listen_ep.has_value());
    ASSERT_NE(listen_ep->port, 0U);

    auto client = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(client.has_value());
    ASSERT_TRUE(client->SetNonBlocking(true).has_value());
    const auto conn_res = client->Connect(*listen_ep);
    ASSERT_TRUE(conn_res.has_value());

    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());
    ASSERT_TRUE(poller->Add(listener->NativeHandle(), harbour::PollEvents::Read).has_value());

    const auto events = poller->Poll(std::chrono::milliseconds(1000));
    ASSERT_TRUE(events.has_value());
    ASSERT_FALSE(events->empty());

    auto accepted = listener->Accept();
    ASSERT_TRUE(accepted.has_value());
    ASSERT_TRUE(accepted->has_value());
    auto& server_conn = (*accepted)->first;
    ASSERT_TRUE(server_conn.SetNonBlocking(true).has_value());

    const std::string msg = "ping-harbour";
    const auto msg_bytes = std::as_bytes(std::span<const char>(msg.data(), msg.size()));
    const auto sent = client->Send(msg_bytes);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->bytes, msg.size());

    std::array<std::byte, 64> recv_buf{};
    std::string received;
    for (int attempt = 0; attempt < 20 && received.size() < msg.size(); ++attempt) {
        const auto rec = server_conn.Recv(recv_buf);
        ASSERT_TRUE(rec.has_value());
        if (rec->bytes > 0) {
            received.append(reinterpret_cast<const char*>(recv_buf.data()), rec->bytes);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    EXPECT_EQ(received, msg);
}

TEST(PlatformPollerTest, WakeUpInterruptsBlockedPollImmediately) {
    auto poller = harbour::Poller::Create();
    ASSERT_TRUE(poller.has_value());

    std::jthread waker([&poller] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        poller->WakeUp();
    });

    const auto start = std::chrono::steady_clock::now();
    const auto events = poller->Poll(std::chrono::milliseconds(2000));
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    ASSERT_TRUE(events.has_value());
    EXPECT_LT(elapsed.count(), 500);
}

TEST(PlatformSocketTest, LoopbackUdpRoundTrip) {
    auto receiver = harbour::NativeSocket::CreateUdp(false);
    ASSERT_TRUE(receiver.has_value());
    ASSERT_TRUE(receiver->SetNonBlocking(true).has_value());
    ASSERT_TRUE(receiver->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0}).has_value());
    const auto recv_ep = receiver->LocalEndpoint();
    ASSERT_TRUE(recv_ep.has_value());

    auto sender = harbour::NativeSocket::CreateUdp(false);
    ASSERT_TRUE(sender.has_value());
    const std::string payload = "udp-ok";
    const auto sent = sender->SendTo(
        std::as_bytes(std::span<const char>(payload.data(), payload.size())), *recv_ep);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(*sent, payload.size());

    std::array<std::byte, 64> buf{};
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto got = receiver->RecvFrom(buf);
    ASSERT_TRUE(got.has_value());
    ASSERT_TRUE(got->has_value());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), (*got)->first), payload);
}

TEST(PlatformFileTest, SparseWriteAtAndReadAtRoundTrip) {
    const auto path = UniqueTempFile("sparse_test.bin");
    std::filesystem::remove(path);

    {
        auto file = harbour::NativeFile::OpenReadWrite(path, true);
        ASSERT_TRUE(file.has_value());
        ASSERT_TRUE(file->EnableSparse().has_value());
        ASSERT_TRUE(file->SetLength(1048576ULL).has_value());

        const std::string data = "sparse-block";
        const auto written = file->WriteAt(
            524288ULL, std::as_bytes(std::span<const char>(data.data(), data.size())));
        ASSERT_TRUE(written.has_value());
        EXPECT_EQ(*written, data.size());
        ASSERT_TRUE(file->Flush().has_value());
    }

    {
        auto file = harbour::NativeFile::OpenReadOnly(path);
        ASSERT_TRUE(file.has_value());
        const auto sz = file->Size();
        ASSERT_TRUE(sz.has_value());
        EXPECT_EQ(*sz, 1048576ULL);

        std::array<std::byte, 12> out{};
        const auto read_n = file->ReadAt(524288ULL, out);
        ASSERT_TRUE(read_n.has_value());
        EXPECT_EQ(*read_n, 12U);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data()), 12U), "sparse-block");
    }

    std::filesystem::remove(path);
}

TEST(PlatformThreadPoolTest, ExecutesTasksAndShutsDownCleanly) {
    harbour::ThreadPool pool(2);
    std::atomic<int> sum{0};
    auto f1 = pool.Enqueue([&] {
        sum.fetch_add(10, std::memory_order_relaxed);
        return 10;
    });
    auto f2 = pool.Enqueue([&] {
        sum.fetch_add(32, std::memory_order_relaxed);
        return 32;
    });
    EXPECT_EQ(f1.get() + f2.get(), 42);
    EXPECT_EQ(sum.load(std::memory_order_relaxed), 42);
}

TEST(PlatformInterfaceTest, EnumeratesLoopbackAndResolvesUpDownMissing) {
    const auto ifaces = harbour::EnumerateNetworkInterfaces();
    bool saw_loopback = false;
    for (const auto& iface : ifaces) {
        if (iface.is_loopback && iface.is_up && iface.ipv4.has_value()) {
            saw_loopback = true;
            break;
        }
    }
    EXPECT_TRUE(saw_loopback);

    const std::array<harbour::NetworkInterfaceInfo, 2> mock_ifaces{{
        {"WireGuard", "WireGuard Tunnel", true, false, harbour::IpAddress::LoopbackV4(),
         std::nullopt},
        {"Ethernet", "Intel NIC", false, false, harbour::IpAddress::LoopbackV4(), std::nullopt},
    }};

    const auto any_res = harbour::ResolveBoundInterface("", mock_ifaces);
    EXPECT_FALSE(any_res.requested);
    EXPECT_TRUE(any_res.available);

    const auto up_res = harbour::ResolveBoundInterface("WireGuard", mock_ifaces);
    EXPECT_TRUE(up_res.requested);
    EXPECT_TRUE(up_res.available);
    EXPECT_EQ(up_res.ipv4, harbour::IpAddress::LoopbackV4());

    const auto down_res = harbour::ResolveBoundInterface("Ethernet", mock_ifaces);
    EXPECT_TRUE(down_res.requested);
    EXPECT_FALSE(down_res.available);
    EXPECT_FALSE(down_res.ipv4.has_value());

    const auto missing_res = harbour::ResolveBoundInterface("NonExistent", mock_ifaces);
    EXPECT_TRUE(missing_res.requested);
    EXPECT_FALSE(missing_res.available);
}
