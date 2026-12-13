#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "dht/dht_node.hpp"
#include "net/web_seed_manager.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/torrent_creator.hpp"
#include "tracker/http_client.hpp"

namespace {

[[nodiscard]] std::uint32_t IntegCrc32(std::span<const std::byte> data) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::byte v : data) {
        crc ^= std::to_integer<std::uint8_t>(v);
        for (int i = 0; i < 8; ++i) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

[[nodiscard]] std::vector<std::byte> GzipCompressStored(std::string_view text) {
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    const std::span<const std::byte> span(raw, text.size());
    std::vector<std::byte> gz{
        std::byte{0x1F}, std::byte{0x8B}, std::byte{0x08}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x03},
    };
    const std::uint16_t len = static_cast<std::uint16_t>(span.size());
    const std::uint16_t nlen = static_cast<std::uint16_t>(len ^ 0xFFFFU);
    gz.push_back(std::byte{0x01});
    gz.push_back(static_cast<std::byte>(len & 0xFFU));
    gz.push_back(static_cast<std::byte>((len >> 8U) & 0xFFU));
    gz.push_back(static_cast<std::byte>(nlen & 0xFFU));
    gz.push_back(static_cast<std::byte>((nlen >> 8U) & 0xFFU));
    gz.insert(gz.end(), span.begin(), span.end());
    const std::uint32_t crc = IntegCrc32(span);
    const std::uint32_t isize = static_cast<std::uint32_t>(span.size());
    for (int i = 0; i < 4; ++i) {
        gz.push_back(static_cast<std::byte>((crc >> (i * 8)) & 0xFFU));
    }
    for (int i = 0; i < 4; ++i) {
        gz.push_back(static_cast<std::byte>((isize >> (i * 8)) & 0xFFU));
    }
    return gz;
}

TEST(HardeningIntegrationTest, HttpClientDecompressesGzipResponseAndWebSeedBacksOffOn429) {
    auto listener = harbour::NativeSocket::CreateTcp(false);
    ASSERT_TRUE(listener.has_value());
    ASSERT_TRUE(listener->Bind(harbour::Endpoint{harbour::IpAddress::LoopbackV4(), 0U}).has_value());
    ASSERT_TRUE(listener->Listen(8).has_value());
    const auto ep = listener->LocalEndpoint();
    ASSERT_TRUE(ep.has_value());

    std::atomic<int> requests_seen{0};
    std::jthread srv([&](std::stop_token st) {
        while (!st.stop_requested()) {
            auto pol = harbour::Poller::Create();
            if (!pol) {
                break;
            }
            (void)pol->Add(listener->NativeHandle(), harbour::PollEvents::Read);
            auto ev = pol->Poll(std::chrono::milliseconds(50));
            if (!ev || ev->empty()) {
                continue;
            }
            auto client = listener->Accept();
            if (!client || !client->has_value()) {
                continue;
            }
            std::array<std::byte, 2048> req_buf{};
            for (int w = 0; w < 20; ++w) {
                auto rd = (*client)->first.Recv(req_buf);
                if (rd && rd->bytes > 0) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            const std::string req_sv(reinterpret_cast<const char*>(req_buf.data()), 64);
            const int n = ++requests_seen;
            std::string wire;
            if (req_sv.find("/gz") != std::string::npos) {
                const auto gz = GzipCompressStored("d8:intervali60e5:peers0:e");
                wire = std::format(
                    "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: {}\r\n"
                    "Connection: close\r\n\r\n",
                    gz.size());
                wire.append(reinterpret_cast<const char*>(gz.data()), gz.size());
            } else {
                wire = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 5\r\nContent-Length: 0\r\n"
                       "Connection: close\r\n\r\n";
                (void)n;
            }
            (void)(*client)->first.Send(
                std::as_bytes(std::span<const char>(wire.data(), wire.size())));
        }
    });

    const auto gz_resp =
        harbour::HttpClient::Get(std::format("http://127.0.0.1:{}/gz", ep->port));
    ASSERT_TRUE(gz_resp.has_value()) << gz_resp.error().message;
    EXPECT_EQ(gz_resp->status_code, 200);
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(gz_resp->body.data()),
                               gz_resp->body.size()),
              "d8:intervali60e5:peers0:e");

    // WebSeed 429 Retry-After triggers cooldown so second request is short-circuited.
    const auto root = std::filesystem::temp_directory_path() / "harbour_ws_backoff";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        std::ofstream f(root / "file.bin", std::ios::binary);
        std::string buf(16384U, 'A');
        f.write(buf.data(), static_cast<std::streamsize>(buf.size()));
    }
    harbour::TorrentCreateOptions copts;
    copts.source_path = root / "file.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 16384U;
    const auto tbytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(tbytes.has_value());
    const auto meta = harbour::ParseTorrentBytes(*tbytes);
    ASSERT_TRUE(meta.has_value());

    harbour::WebSeedManager wsm([]() {});
    const std::string ws_url = std::format("http://127.0.0.1:{}/file.bin", ep->port);
    wsm.RequestPiece(1U, ws_url, *meta, 0U);
    for (int i = 0; i < 100 && !wsm.IsUrlCoolingDown(ws_url); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    EXPECT_TRUE(wsm.IsUrlCoolingDown(ws_url));
    const int count_after_first = requests_seen.load();
    wsm.RequestPiece(1U, ws_url, *meta, 0U);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(requests_seen.load(), count_after_first);

    srv.request_stop();
    std::filesystem::remove_all(root);
}

TEST(HardeningIntegrationTest, ParallelDiskManagerRechecksValidAndCorruptPieces) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_parallel_disk";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const std::size_t kPieceLen = 16384U;
    const std::size_t kPieces = 6U;
    std::vector<std::byte> payload(kPieceLen * kPieces);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>((i * 17U) & 0xFFU);
    }
    {
        std::ofstream out(root / "data.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = root / "data.bin";
    copts.version = harbour::TorrentVersion::Hybrid;
    copts.piece_length = kPieceLen;
    const auto tbytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(tbytes.has_value());
    const auto meta = harbour::ParseTorrentBytes(*tbytes);
    ASSERT_TRUE(meta.has_value());

    // Corrupt piece 2 on disk.
    {
        std::fstream io(root / "data.bin", std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(static_cast<std::streamoff>(2U * kPieceLen));
        const char bad = static_cast<char>(0xFF);
        io.write(&bad, 1);
    }

    {
        harbour::DiskManager disk(4U, 4ULL * 1024ULL * 1024ULL, []() {});
        ASSERT_TRUE(disk.RegisterTorrent(1U, *meta, root, {}).has_value());
        disk.AsyncCheckExistingData(1U);

        std::optional<harbour::DiskCheckResult> check_res;
        for (int i = 0; i < 200 && !check_res.has_value(); ++i) {
            for (auto& comp : disk.PopCompletions()) {
                if (auto* cr = std::get_if<harbour::DiskCheckResult>(&comp)) {
                    check_res = *cr;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ASSERT_TRUE(check_res.has_value());
        ASSERT_TRUE(check_res->have_pieces.has_value());
        ASSERT_EQ(check_res->have_pieces->size(), kPieces);
        EXPECT_TRUE((*check_res->have_pieces)[0]);
        EXPECT_TRUE((*check_res->have_pieces)[1]);
        EXPECT_FALSE((*check_res->have_pieces)[2]);
        EXPECT_TRUE((*check_res->have_pieces)[3]);
        EXPECT_TRUE((*check_res->have_pieces)[4]);
        EXPECT_TRUE((*check_res->have_pieces)[5]);
    }

    std::filesystem::remove_all(root);
}

} // namespace
