#include <benchmark/benchmark.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "bencode/bencode.hpp"
#include "core/inflate.hpp"
#include "crypto/merkle_tree.hpp"
#include "crypto/sha1.hpp"
#include "crypto/sha256.hpp"
#include "dht/dht_security.hpp"
#include "peer/peer_priority.hpp"
#include "session/session.hpp"
#include "storage/block_cache.hpp"
#include "storage/disk_manager.hpp"
#include "swarm/piece_picker.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

harbour::TorrentMeta MakeBenchMeta(std::uint32_t piece_count, std::uint32_t piece_len) {
    const std::uint64_t total = static_cast<std::uint64_t>(piece_count) * piece_len;
    std::string hashes(static_cast<std::size_t>(piece_count) * 20U, 'a');
    harbour::BencodeDict info;
    info.emplace("name", harbour::BencodeValue{std::string("bench.bin")});
    info.emplace("length", harbour::BencodeValue{static_cast<std::int64_t>(total)});
    info.emplace("piece length", harbour::BencodeValue{static_cast<std::int64_t>(piece_len)});
    info.emplace("pieces", harbour::BencodeValue{std::move(hashes)});
    harbour::BencodeDict root;
    root.emplace("info", harbour::BencodeValue{std::move(info)});
    return harbour::ParseTorrentBytes(
               harbour::EncodeBencode(harbour::BencodeValue{std::move(root)}))
        .value();
}

void BM_PiecePickerSelection(benchmark::State& state) {
    const auto piece_count = static_cast<std::uint32_t>(state.range(0));
    const auto peer_count = static_cast<std::size_t>(state.range(1));
    constexpr std::uint32_t kPieceLen = 262144U;

    const auto meta = MakeBenchMeta(piece_count, kPieceLen);
    std::vector<bool> have(piece_count, false);
    std::vector<harbour::FilePriority> prios{harbour::FilePriority::Normal};
    harbour::PiecePicker picker(meta, have, prios);

    std::vector<std::vector<bool>> peer_bfs(peer_count, std::vector<bool>(piece_count, false));
    for (std::size_t p = 0; p < peer_count; ++p) {
        for (std::uint32_t i = 0; i < piece_count; ++i) {
            if (((i + p) % 3U) != 0U) {
                peer_bfs[p][i] = true;
            }
        }
        picker.AddPeerBitfield(peer_bfs[p]);
    }

    std::size_t peer_idx = 0;
    for (auto _ : state) {
        const std::uint64_t peer_id = static_cast<std::uint64_t>(peer_idx % peer_count) + 1ULL;
        auto picked = picker.PickNextBlocks(peer_id, peer_bfs[peer_idx % peer_count], 4U);
        benchmark::DoNotOptimize(picked);
        for (const auto& blk : picked) {
            picker.CancelPeerRequests(peer_id);
            (void)blk;
            break;
        }
        ++peer_idx;
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_Sha1Hash(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    std::vector<std::byte> buf(size, std::byte{0x5A});
    for (auto _ : state) {
        auto digest = harbour::Sha1Digest(buf);
        benchmark::DoNotOptimize(digest);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
}

void BM_Sha256Hash(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    std::vector<std::byte> buf(size, std::byte{0x5A});
    for (auto _ : state) {
        auto digest = harbour::Sha256Digest(buf);
        benchmark::DoNotOptimize(digest);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
}

void BM_MerklePieceRoot(benchmark::State& state) {
    const auto piece_len = static_cast<std::uint32_t>(state.range(0));
    std::vector<std::byte> buf(piece_len, std::byte{0x3C});
    for (auto _ : state) {
        auto root = harbour::ComputePieceRoot(buf, piece_len, true);
        benchmark::DoNotOptimize(root);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(piece_len));
}

void BM_BlockCacheHit(benchmark::State& state) {
    constexpr std::size_t kBlockSize = 16384U;
    constexpr std::uint32_t kNumBlocks = 512U;
    harbour::BlockCache cache(16ULL * 1024ULL * 1024ULL);
    for (std::uint32_t i = 0; i < kNumBlocks; ++i) {
        (void)cache.Put(i / 16U, (i % 16U) * kBlockSize,
                        std::vector<std::byte>(kBlockSize, std::byte{0x11}), false);
    }

    std::uint32_t idx = 0;
    for (auto _ : state) {
        const std::uint32_t i = idx % kNumBlocks;
        auto hit = cache.Get(i / 16U, (i % 16U) * kBlockSize);
        benchmark::DoNotOptimize(hit);
        ++idx;
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(kBlockSize));
}

void BM_DiskWriteCoalescing(benchmark::State& state) {
    const auto block_count = static_cast<std::uint32_t>(state.range(0));
    constexpr std::uint32_t kBlockSize = 16384U;
    std::vector<harbour::CachedBlock> template_blocks;
    template_blocks.reserve(block_count);
    auto shared_blk = std::make_shared<const std::vector<std::byte>>(kBlockSize, std::byte{0x22});
    for (std::uint32_t i = 0; i < block_count; ++i) {
        template_blocks.push_back(harbour::CachedBlock{
            .piece = i / 16U,
            .offset = (i % 16U) * kBlockSize,
            .data = shared_blk,
            .dirty = true,
        });
    }

    for (auto _ : state) {
        auto copy = template_blocks;
        auto spans = harbour::CoalesceBlockRuns(std::move(copy));
        benchmark::DoNotOptimize(spans);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(block_count) *
                            static_cast<std::int64_t>(kBlockSize));
}

void BM_LoopbackSwarmTransfer(benchmark::State& state) {
    const auto leech_count = static_cast<std::size_t>(state.range(0));
    const auto root = std::filesystem::temp_directory_path() / "harbour_bench_swarm";
    std::filesystem::remove_all(root);
    const auto seed_dir = root / "seed";
    std::filesystem::create_directories(seed_dir);

    constexpr std::size_t kPayloadBytes = 512ULL * 1024ULL;
    {
        std::ofstream out(seed_dir / "payload.bin", std::ios::binary);
        std::vector<char> data(kPayloadBytes, 'H');
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "payload.bin";
    copts.version = harbour::TorrentVersion::V1;
    copts.piece_length = 32768U;
    const auto torrent_bytes = harbour::CreateTorrentBytes(copts).value();

    for (auto _ : state) {
        state.PauseTiming();
        harbour::SessionSettings s_cfg;
        s_cfg.listen_port = 0;
        s_cfg.enable_dht = false;
        s_cfg.enable_lsd = false;
        s_cfg.enable_port_mapping = false;
        s_cfg.download_dir = seed_dir;
        harbour::Session seeder(s_cfg);
        (void)seeder.Start();
        (void)seeder.AddTorrentBytes(torrent_bytes, seed_dir);

        const auto deadline_seed = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline_seed) {
            const auto snap = seeder.GetSnapshot();
            if (!snap->torrents.empty() &&
                snap->torrents[0].state == harbour::TorrentState::Seeding) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        const auto s_port = seeder.ListenPort();
        std::vector<std::unique_ptr<harbour::Session>> leechers;
        std::vector<harbour::TorrentId> leech_ids;
        for (std::size_t i = 0; i < leech_count; ++i) {
            const auto ldir = root / ("leech_" + std::to_string(i));
            std::filesystem::remove_all(ldir);
            std::filesystem::create_directories(ldir);
            harbour::SessionSettings lcfg = s_cfg;
            lcfg.download_dir = ldir;
            auto l = std::make_unique<harbour::Session>(lcfg);
            (void)l->Start();
            auto lid = l->AddTorrentBytes(torrent_bytes, ldir).value();
            leech_ids.push_back(lid);
            leechers.push_back(std::move(l));
        }
        state.ResumeTiming();

        for (std::size_t i = 0; i < leech_count; ++i) {
            leechers[i]->AddTorrentPeer(leech_ids[i],
                                        harbour::Endpoint{harbour::IpAddress::LoopbackV4(), s_port});
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline) {
            bool all_done = true;
            for (const auto& l : leechers) {
                const auto snap = l->GetSnapshot();
                if (snap->torrents.empty() ||
                    snap->torrents[0].state != harbour::TorrentState::Seeding) {
                    all_done = false;
                    break;
                }
            }
            if (all_done) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        state.PauseTiming();
        for (auto& l : leechers) {
            l->Stop();
        }
        seeder.Stop();
        state.ResumeTiming();
    }

    std::filesystem::remove_all(root);
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(kPayloadBytes * leech_count));
}

void BM_BlockCacheCollectPiece(benchmark::State& state) {
    const auto total_blocks = static_cast<std::uint32_t>(state.range(0));
    constexpr std::size_t kBlockSize = 16384U;
    harbour::BlockCache cache(static_cast<std::size_t>(total_blocks) * kBlockSize * 2U);
    auto buf = std::make_shared<const std::vector<std::byte>>(kBlockSize, std::byte{0x44});
    for (std::uint32_t i = 0U; i < total_blocks; ++i) {
        (void)cache.Put(i / 16U, (i % 16U) * kBlockSize, buf, false);
    }
    std::uint32_t piece = 0U;
    const std::uint32_t piece_count = std::max<std::uint32_t>(1U, total_blocks / 16U);
    for (auto _ : state) {
        auto blocks = cache.CollectPieceBlocks(piece % piece_count);
        benchmark::DoNotOptimize(blocks);
        ++piece;
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_PeerPriorityBep40(benchmark::State& state) {
    const harbour::Endpoint local{harbour::IpAddress::Parse("192.0.2.10").value(), 51413};
    const harbour::Endpoint remote{harbour::IpAddress::Parse("198.51.100.77").value(), 6881};
    for (auto _ : state) {
        auto prio = harbour::ComputePeerPriority(local, remote);
        benchmark::DoNotOptimize(prio);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_Bep42Verify(benchmark::State& state) {
    const auto ip = harbour::IpAddress::Parse("124.31.75.21").value();
    const auto id = harbour::GenerateBep42NodeId(ip, 1U);
    for (auto _ : state) {
        bool ok = harbour::VerifyBep42NodeId(id, ip);
        benchmark::DoNotOptimize(ok);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_Bep33BloomEstimate(benchmark::State& state) {
    harbour::DhtBloomFilter bf;
    for (int i = 1; i <= 50; ++i) {
        bf.Insert(harbour::IpAddress::Parse("203.0.113." + std::to_string(i)).value());
    }
    for (auto _ : state) {
        auto est = bf.EstimateCount();
        benchmark::DoNotOptimize(est);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_InflateGzip(benchmark::State& state) {
    const std::string text(4096U, 'H');
    std::vector<std::byte> gz{
        std::byte{0x1F}, std::byte{0x8B}, std::byte{0x08}, std::byte{0x00}, std::byte{0x00},
        std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x03},
        std::byte{0x01}, std::byte{0x00}, std::byte{0x10}, std::byte{0xFF}, std::byte{0xEF},
    };
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    gz.insert(gz.end(), raw, raw + text.size());
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < text.size(); ++i) {
        crc ^= static_cast<std::uint8_t>(text[i]);
        for (int b = 0; b < 8; ++b) {
            const std::uint32_t mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    crc = ~crc;
    for (int i = 0; i < 4; ++i)
        gz.push_back(static_cast<std::byte>((crc >> (i * 8)) & 0xFFU));
    const std::uint32_t isize = static_cast<std::uint32_t>(text.size());
    for (int i = 0; i < 4; ++i)
        gz.push_back(static_cast<std::byte>((isize >> (i * 8)) & 0xFFU));

    for (auto _ : state) {
        auto out = harbour::InflateGzip(gz);
        benchmark::DoNotOptimize(out);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(text.size()));
}

void BM_DiskCheckAllPiecesParallel(benchmark::State& state) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_bench_disk_check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    constexpr std::size_t kPieceLen = 262144U;
    constexpr std::size_t kPieces = 16U;
    std::vector<std::byte> payload(kPieceLen * kPieces, std::byte{0x5A});
    {
        std::ofstream out(root / "bench.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }
    harbour::TorrentCreateOptions copts;
    copts.source_path = root / "bench.bin";
    copts.version = harbour::TorrentVersion::Hybrid;
    copts.piece_length = kPieceLen;
    const auto meta = harbour::ParseTorrentBytes(harbour::CreateTorrentBytes(copts).value()).value();
    {
        harbour::DiskManager disk(4U, 8ULL * 1024ULL * 1024ULL, []() {});
        (void)disk.RegisterTorrent(1U, meta, root, {});

        for (auto _ : state) {
            disk.AsyncCheckExistingData(1U);
            bool done = false;
            while (!done) {
                for (auto& comp : disk.PopCompletions()) {
                    if (std::holds_alternative<harbour::DiskCheckResult>(comp)) {
                        done = true;
                    }
                }
                if (!done) {
                    std::this_thread::yield();
                }
            }
        }
    }
    std::filesystem::remove_all(root);
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(payload.size()));
}

} // namespace

BENCHMARK(BM_PiecePickerSelection)
    ->Args({1000, 32})
    ->Args({10000, 64})
    ->Args({100000, 64});
BENCHMARK(BM_Sha1Hash)->Arg(262144)->Arg(1048576);
BENCHMARK(BM_Sha256Hash)->Arg(262144)->Arg(1048576);
BENCHMARK(BM_MerklePieceRoot)->Arg(262144)->Arg(1048576);
BENCHMARK(BM_BlockCacheHit);
BENCHMARK(BM_BlockCacheCollectPiece)->Arg(512)->Arg(2048);
BENCHMARK(BM_DiskWriteCoalescing)->Arg(64)->Arg(512);
BENCHMARK(BM_PeerPriorityBep40);
BENCHMARK(BM_Bep42Verify);
BENCHMARK(BM_Bep33BloomEstimate);
BENCHMARK(BM_InflateGzip);
BENCHMARK(BM_DiskCheckAllPiecesParallel)->Iterations(5);
BENCHMARK(BM_LoopbackSwarmTransfer)->Arg(1)->Arg(4)->Iterations(2);
