#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "platform/endpoint.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"

namespace {

std::vector<std::byte> MakeBytes(std::size_t len, std::uint8_t seed) {
    std::vector<std::byte> out(len);
    for (std::size_t i = 0; i < len; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 29U + (i >> 2U)) & 0xFFU);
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

TEST(AutomationIntegrationTest, WatchFolderAutoIngestsAndRenamesTorrent) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_watch_integ";
    const auto watch_dir = root / "watch";
    const auto src_dir = root / "src";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(watch_dir);
    std::filesystem::create_directories(src_dir);
    std::filesystem::create_directories(dl_dir);

    const auto payload = MakeBytes(24576U, 3U);
    {
        std::ofstream out(src_dir / "watched.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = src_dir / "watched.bin";
    copts.piece_length = 16384U;
    const auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings cfg;
    cfg.download_dir = dl_dir;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.watch_folders.push_back(harbour::WatchFolderConfig{
        .watch_dir = watch_dir,
        .category = "AutoCat",
        .save_path = {}
    });

    harbour::Session session(cfg);
    ASSERT_TRUE(session.Start().has_value());

    {
        std::ofstream tf(watch_dir / "auto.torrent", std::ios::binary);
        tf.write(reinterpret_cast<const char*>(torrent->data()), static_cast<std::streamsize>(torrent->size()));
    }

    bool ingested = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].category == "AutoCat") {
            ingested = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(ingested);
    EXPECT_FALSE(std::filesystem::exists(watch_dir / "auto.torrent"));
    EXPECT_TRUE(std::filesystem::exists(watch_dir / "auto.torrent.added"));

    session.Stop();
    std::filesystem::remove_all(root);
}

class CompletionPolicyIntegrationTest
    : public testing::TestWithParam<harbour::CompletionModeOverride> {};

TEST_P(CompletionPolicyIntegrationTest, FinalizesStagingAndRunsCompletionHook) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_staging_hook_integ";
    const auto seed_dir = root / "seed";
    const auto inc_dir = root / "incomplete";
    const auto final_dir = root / "final";
    const auto marker_file = root / "hook_marker.txt";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(seed_dir / "pack");
    std::filesystem::create_directories(inc_dir);
    std::filesystem::create_directories(final_dir);

    const auto f1 = MakeBytes(32768U, 13U);
    const auto f2 = MakeBytes(20000U, 27U);
    {
        std::ofstream o1(seed_dir / "pack" / "a.bin", std::ios::binary);
        o1.write(reinterpret_cast<const char*>(f1.data()), static_cast<std::streamsize>(f1.size()));
        std::ofstream o2(seed_dir / "pack" / "b.bin", std::ios::binary);
        o2.write(reinterpret_cast<const char*>(f2.data()), static_cast<std::streamsize>(f2.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = seed_dir / "pack";
    copts.piece_length = 16384U;
    const auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings seed_cfg;
    seed_cfg.download_dir = seed_dir;
    seed_cfg.listen_port = 0;
    seed_cfg.enable_dht = false;
    seed_cfg.enable_lsd = false;
    seed_cfg.enable_port_mapping = false;
    harbour::Session seeder(seed_cfg);
    ASSERT_TRUE(seeder.Start().has_value());
    ASSERT_TRUE(seeder.AddTorrentBytes(*torrent, seed_dir).has_value());
    ASSERT_TRUE(WaitUntilSeeding(seeder, std::chrono::seconds(10)));

    harbour::SessionSettings dl_cfg;
    dl_cfg.download_dir = final_dir;
    dl_cfg.listen_port = 0;
    dl_cfg.enable_dht = false;
    dl_cfg.enable_lsd = false;
    dl_cfg.enable_port_mapping = false;
    dl_cfg.pause_on_complete = true;
    dl_cfg.storage_staging.use_incomplete_dir = true;
    dl_cfg.storage_staging.incomplete_dir = inc_dir;
    dl_cfg.storage_staging.append_incomplete_ext = true;
    dl_cfg.completion.run_external_command = true;
    dl_cfg.completion.command_template =
        "cmd.exe /c echo %N^|%I > \"" + marker_file.string() + "\"";

    harbour::Session leecher(dl_cfg);
    ASSERT_TRUE(leecher.Start().has_value());
    const auto tid =
        leecher.AddTorrentBytes(*torrent, final_dir, {}, {}, std::nullopt, false, GetParam());
    const auto expected = GetParam() == harbour::CompletionModeOverride::Seed
                              ? harbour::TorrentState::Seeding
                              : harbour::TorrentState::Paused;
    ASSERT_TRUE(tid.has_value());
    leecher.AddTorrentPeer(*tid, harbour::Endpoint{harbour::IpAddress::LoopbackV4(), seeder.ListenPort()});

    bool finalized_in_final = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snap = leecher.GetSnapshot();
        if (!snap->torrents.empty() && snap->torrents[0].state == expected &&
            snap->torrents[0].progress == 1.0 &&
            std::filesystem::exists(final_dir / "pack" / "a.bin") &&
            std::filesystem::exists(final_dir / "pack" / "b.bin") &&
            std::filesystem::exists(marker_file)) {
            finalized_in_final = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    EXPECT_TRUE(finalized_in_final);
    EXPECT_FALSE(std::filesystem::exists(final_dir / "pack" / "a.bin.!hb"));
    EXPECT_FALSE(std::filesystem::exists(final_dir / "pack" / "b.bin.!hb"));
    EXPECT_EQ(ReadFileAll(final_dir / "pack" / "a.bin"), f1);
    EXPECT_EQ(ReadFileAll(final_dir / "pack" / "b.bin"), f2);

    const auto notices = leecher.PopCompletionNotices();
    ASSERT_EQ(notices.size(), 1U);
    EXPECT_EQ(notices[0].name, "pack");
    leecher.ResumeTorrent(*tid);
    EXPECT_TRUE(WaitUntilSeeding(leecher, std::chrono::seconds(5)));
    EXPECT_TRUE(leecher.PopCompletionNotices().empty());

    leecher.Stop();
    seeder.Stop();
    std::filesystem::remove_all(root);
}

INSTANTIATE_TEST_SUITE_P(CompletionModes, CompletionPolicyIntegrationTest,
                         testing::Values(harbour::CompletionModeOverride::Global,
                                         harbour::CompletionModeOverride::Seed));

TEST(AutomationIntegrationTest, AltSpeedToggleAndPerTorrentSeedingOverridesWork) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_alt_speed_integ";
    const auto state_dir = root / "state";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(dl_dir);

    const auto payload = MakeBytes(16384U, 44U);
    {
        std::ofstream out(dl_dir / "item.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }
    harbour::TorrentCreateOptions copts;
    copts.source_path = dl_dir / "item.bin";
    copts.piece_length = 16384U;
    const auto torrent = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings cfg;
    cfg.download_dir = dl_dir;
    cfg.state_dir = state_dir;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    cfg.download_limit_bps = 1000000ULL;
    cfg.upload_limit_bps = 500000ULL;
    cfg.alt_speed.download_limit_bps = 128000ULL;
    cfg.alt_speed.upload_limit_bps = 32000ULL;

    {
        harbour::Session session(cfg);
        ASSERT_TRUE(session.Start().has_value());
        const auto tid = session.AddTorrentBytes(*torrent, dl_dir);
        ASSERT_TRUE(tid.has_value());

        session.SetAltSpeedEnabled(true);
        session.SetTorrentSeedingOverrides(*tid, 1.75, 45);

        bool applied = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto snap = session.GetSnapshot();
            if (snap->alt_speed_active && snap->effective_download_limit_bps == 128000ULL &&
                snap->effective_upload_limit_bps == 32000ULL && !snap->torrents.empty() &&
                snap->torrents[0].seed_time_override_minutes == 45) {
                applied = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(applied);
        session.Stop();
    }

    {
        harbour::Session restarted(cfg);
        ASSERT_TRUE(restarted.Start().has_value());
        const auto snap = restarted.GetSnapshot();
        ASSERT_FALSE(snap->torrents.empty());
        EXPECT_DOUBLE_EQ(snap->torrents[0].seed_ratio_override, 1.75);
        EXPECT_EQ(snap->torrents[0].seed_time_override_minutes, 45);
        restarted.Stop();
    }

    std::filesystem::remove_all(root);
}

class SavedSeedingStateIntegrationTest : public testing::TestWithParam<bool> {};

TEST_P(SavedSeedingStateIntegrationTest, AppliesPolicyWithoutDeletingPayload) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_seed_limit_remove_integ";
    const auto state = root / "state";
    const auto downloads = root / "downloads";
    const auto source = downloads / "sample.bin";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(downloads);
    const auto payload = MakeBytes(16384U, 53U);
    {
        std::ofstream out(source, std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
    }
    harbour::TorrentCreateOptions options;
    options.source_path = source;
    options.piece_length = 16384U;
    const auto torrent = harbour::CreateTorrentBytes(options);
    ASSERT_TRUE(torrent.has_value());

    harbour::SessionSettings cfg;
    cfg.download_dir = downloads;
    cfg.state_dir = state;
    cfg.listen_port = 0;
    cfg.enable_dht = false;
    cfg.enable_lsd = false;
    cfg.enable_port_mapping = false;
    {
        harbour::Session session(cfg);
        ASSERT_TRUE(session.Start().has_value());
        ASSERT_TRUE(session.AddTorrentBytes(*torrent).has_value());
        ASSERT_TRUE(WaitUntilSeeding(session, std::chrono::seconds(5)));
        session.Stop();
    }

    std::filesystem::path resume_path;
    for (const auto& entry : std::filesystem::directory_iterator(state / "torrents")) {
        if (entry.path().extension() == ".resume") {
            resume_path = entry.path();
        }
    }
    ASSERT_FALSE(resume_path.empty());
    auto resume = harbour::DecodeResumeData(ReadFileAll(resume_path));
    ASSERT_TRUE(resume.has_value());
    const bool interrupted_completion = GetParam();
    resume->completion_pending = interrupted_completion;
    if (interrupted_completion) {
        resume->final_save_path = (root / "final").string();
    } else {
        resume->seeding_seconds = 60U;
    }
    const auto encoded = harbour::EncodeResumeData(*resume);
    {
        std::ofstream out(resume_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(encoded.data()),
                  static_cast<std::streamsize>(encoded.size()));
    }

    if (interrupted_completion) {
        cfg.pause_on_complete = true;
    } else {
        cfg.seed_time_limit_minutes = 1U;
        cfg.seed_limit_action = harbour::SeedLimitAction::RemoveTorrent;
    }
    harbour::Session restarted(cfg);
    ASSERT_TRUE(restarted.Start().has_value());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    if (interrupted_completion) {
        bool paused = false;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto snap = restarted.GetSnapshot();
            if (!snap->torrents.empty() && snap->torrents.front().state == harbour::TorrentState::Paused) {
                paused = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_TRUE(paused);
        EXPECT_EQ(ReadFileAll(root / "final" / "sample.bin"), payload);
        EXPECT_EQ(restarted.PopCompletionNotices().size(), 1U);
    } else {
        while (std::filesystem::exists(resume_path) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_FALSE(std::filesystem::exists(resume_path));
        EXPECT_EQ(ReadFileAll(source), payload);
    }
    restarted.Stop();
    std::filesystem::remove_all(root);
}

INSTANTIATE_TEST_SUITE_P(ResumePolicies, SavedSeedingStateIntegrationTest,
                         testing::Bool(), [](const testing::TestParamInfo<bool>& info) {
                             return info.param ? "InterruptedCompletion" : "SeedLimitRemoval";
                         });
