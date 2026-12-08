#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "crypto/sha1.hpp"
#include "session/session.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/url.hpp"

namespace {

std::vector<std::byte> MakePayload(std::size_t len) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((i * 41U + 7U) & 0xFFU);
    }
    return out;
}

std::vector<std::byte> ReadFileAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto sz = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::byte> buf(sz);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

} // namespace

TEST(MagnetTransferIntegrationTest, FetchesMetadataViaBep9AndCompletesDownload) {
    const auto root_dir = std::filesystem::temp_directory_path() / "harbour_magnet_integ";
    const auto seed_dir = root_dir / "seed";
    const auto leech_dir = root_dir / "leech";
    std::filesystem::remove_all(root_dir);
    std::filesystem::create_directories(seed_dir);
    std::filesystem::create_directories(leech_dir);

    const auto payload = MakePayload(128000);
    {
        std::ofstream out(seed_dir / "magnet_data.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    constexpr std::uint32_t kPieceLen = 32768U;
    std::string pieces;
    for (std::size_t off = 0; off < payload.size(); off += kPieceLen) {
        const std::size_t len = std::min<std::size_t>(kPieceLen, payload.size() - off);
        const auto d = harbour::Sha1Digest(std::span<const std::byte>(payload.data() + off, len));
        pieces.append(reinterpret_cast<const char*>(d.data()), d.size());
    }

    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("magnet_data.bin")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(payload.size())});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(kPieceLen)});
    info.emplace("pieces", harbour::BencodeValue{std::move(pieces)});
    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    const auto torrent_bytes = harbour::EncodeBencode(harbour::BencodeValue{std::move(root)});
    const auto meta = harbour::ParseTorrentBytes(torrent_bytes).value();

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    seed_cfg.encryption = harbour::EncryptionPolicy::Disable;
    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(torrent_bytes, seed_dir).has_value());

    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        bool ready = false;
        while (!ready && std::chrono::steady_clock::now() < deadline) {
            const auto snap = seeder.GetSnapshot();
            if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
                ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(ready);
    }

    const std::string magnet_uri = std::format(
        "magnet:?xt=urn:btih:{}&dn=magnet_data.bin&x.pe=127.0.0.1:{}",
        meta.InfoHashHex(),
        seeder.ListenPort()
    );

    harbour::SessionSettings leech_cfg;
    leech_cfg.download_dir = leech_dir;
    leech_cfg.listen_port = 0;
    leech_cfg.enable_dht = false;
    leech_cfg.enable_lsd = false;
    leech_cfg.enable_port_mapping = false;
    leech_cfg.encryption = harbour::EncryptionPolicy::Disable;
    harbour::Session leecher(leech_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    ASSERT_TRUE(leecher.AddMagnet(magnet_uri, leech_dir).has_value());

    bool completed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!completed && std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == harbour::TorrentState::Seeding) {
            completed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    EXPECT_TRUE(completed);

    leecher.Stop();
    seeder.Stop();
    EXPECT_EQ(ReadFileAll(leech_dir / "magnet_data.bin"), payload);
    std::filesystem::remove_all(root_dir);
}
