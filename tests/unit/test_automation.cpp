#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/sha1.hpp"
#include "session/automation.hpp"
#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"

namespace {

TEST(AutomationTest, LegacyRemoteSettingsLoadWithoutBeingReencoded) {
    constexpr std::string_view legacy =
        "d11:listen_porti51413e15:web_api_enabledi1e12:web_api_host9:127.0.0.1"
        "12:web_api_porti8080e13:web_api_token6:legacye";
    const auto settings = harbour::DecodeSettings(std::as_bytes(std::span(legacy)));
    ASSERT_TRUE(settings.has_value());
    EXPECT_EQ(settings->listen_port, 51413U);

    const auto encoded = harbour::EncodeSettings(*settings);
    const std::string_view wire(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    EXPECT_EQ(wire.find("web_api_"), std::string_view::npos);
    const auto reloaded = harbour::DecodeSettings(encoded);
    ASSERT_TRUE(reloaded.has_value());
    EXPECT_EQ(reloaded->listen_port, 51413U);
}

std::vector<std::byte> MakePattern(std::size_t n, std::uint8_t seed) {
    std::vector<std::byte> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<std::byte>((seed + i * 19U) & 0xFFU);
    }
    return out;
}

} // namespace

TEST(AutomationUnitTest, BandwidthSchedulerHandlesWindowsDaysAndManualOverride) {
    harbour::AltSpeedSettings cfg;
    cfg.schedule_enabled = true;
    cfg.start_minute = 22U * 60U; // 22:00
    cfg.end_minute = 6U * 60U;    // 06:00 overnight
    cfg.days = harbour::ScheduleDays::Weekdays;

    // Monday 23:00 -> active; Monday 12:00 -> inactive; Sunday 23:00 -> inactive
    EXPECT_TRUE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 1, 23 * 60));
    EXPECT_TRUE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 5, 5 * 60 + 30));
    EXPECT_FALSE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 1, 12 * 60));
    EXPECT_FALSE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 0, 23 * 60));

    cfg.days = harbour::ScheduleDays::Weekends;
    EXPECT_TRUE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 0, 23 * 60));
    EXPECT_TRUE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 6, 1 * 60));
    EXPECT_FALSE(harbour::BandwidthScheduler::IsScheduleActive(cfg, 3, 23 * 60));

    harbour::BandwidthScheduler sched;
    cfg.enabled = false;
    cfg.schedule_enabled = false;
    sched.Configure(cfg);
    EXPECT_FALSE(sched.IsAltSpeedActive());
    sched.SetManualOverride(true);
    EXPECT_TRUE(sched.IsAltSpeedActive());
}

TEST(AutomationUnitTest, ExpandsAndQuotesCompletionCommandPlaceholders) {
    harbour::CompletionNotice notice;
    notice.torrent_id = 7U;
    notice.name = "Ubuntu Desktop ISO";
    notice.content_path = "C:\\Downloads\\Ubuntu Desktop ISO";
    notice.save_path = "C:\\Downloads";
    notice.info_hash_hex = "0123456789abcdef0123456789abcdef01234567";
    notice.category = "Linux ISOs";
    notice.tags = {"fast", "lts"};

    const std::string cmd = harbour::CompletionCommandRunner::ExpandCommandTemplate(
        "hook.exe --name %N --file %F --dir %D --hash %I --cat %C --tags %L",
        notice
    );
    EXPECT_EQ(
        cmd,
        "hook.exe --name \"Ubuntu Desktop ISO\" --file \"C:\\Downloads\\Ubuntu Desktop ISO\" "
        "--dir C:\\Downloads --hash 0123456789abcdef0123456789abcdef01234567 "
        "--cat \"Linux ISOs\" --tags fast,lts"
    );
}

TEST(AutomationUnitTest, RoundTripsAutomationSettingsAndResumeOverrides) {
    harbour::SessionSettings s;
    s.watch_folders.push_back(harbour::WatchFolderConfig{
        .watch_dir = "C:\\Watch\\ISO",
        .category = "Linux",
        .save_path = "C:\\ISO"
    });
    s.alt_speed.enabled = true;
    s.alt_speed.download_limit_bps = 128000ULL;
    s.alt_speed.upload_limit_bps = 32000ULL;
    s.alt_speed.schedule_enabled = true;
    s.alt_speed.start_minute = 540U;
    s.alt_speed.end_minute = 1080U;
    s.alt_speed.days = harbour::ScheduleDays::Weekdays;
    s.storage_staging.use_incomplete_dir = true;
    s.storage_staging.incomplete_dir = "C:\\Incomplete";
    s.storage_staging.append_incomplete_ext = true;
    s.completion.notify_on_complete = false;
    s.completion.run_external_command = true;
    s.completion.command_template = "cmd /c echo %N";

    const auto enc = harbour::EncodeSettings(s);
    const auto dec = harbour::DecodeSettings(enc);
    ASSERT_TRUE(dec.has_value());
    EXPECT_EQ(dec->watch_folders, s.watch_folders);
    EXPECT_EQ(dec->alt_speed, s.alt_speed);
    EXPECT_EQ(dec->storage_staging, s.storage_staging);
    EXPECT_EQ(dec->completion, s.completion);

    harbour::ResumeData r;
    r.info_hash.fill(std::byte{0x42});
    r.name = "test";
    r.save_path = "C:\\Incomplete";
    r.seed_ratio_override = 2.5;
    r.seed_time_override_minutes = 120;
    r.final_save_path = "C:\\Final";
    r.uses_incomplete_ext = true;

    const auto renc = harbour::EncodeResumeData(r);
    const auto rdec = harbour::DecodeResumeData(renc);
    ASSERT_TRUE(rdec.has_value());
    EXPECT_DOUBLE_EQ(rdec->seed_ratio_override, 2.5);
    EXPECT_EQ(rdec->seed_time_override_minutes, 120);
    EXPECT_EQ(rdec->final_save_path, "C:\\Final");
    EXPECT_TRUE(rdec->uses_incomplete_ext);
}

TEST(AutomationUnitTest, DiskManagerWritesHbExtensionAndFinalizesAtomically) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_hb_ext_unit";
    const auto src_dir = root / "src";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(src_dir);
    std::filesystem::create_directories(dl_dir);

    const auto payload = MakePattern(20000U, 11U);
    {
        std::ofstream out(src_dir / "sample.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    harbour::TorrentCreateOptions copts;
    copts.source_path = src_dir / "sample.bin";
    copts.piece_length = 16384U;
    const auto torrent_bytes = harbour::CreateTorrentBytes(copts);
    ASSERT_TRUE(torrent_bytes.has_value());
    const auto meta = harbour::ParseTorrentBytes(*torrent_bytes);
    ASSERT_TRUE(meta.has_value());

    {
        harbour::DiskManager dm(1U, 1024U * 1024U, {});
        ASSERT_TRUE(dm.RegisterTorrent(1U, *meta, dl_dir, {}, true).has_value());
        dm.AsyncWriteBlock(
            1U, 0U, 0U, std::vector<std::byte>(payload.begin(), payload.begin() + 16384)
        );
        dm.AsyncWriteBlock(
            1U, 1U, 0U, std::vector<std::byte>(payload.begin() + 16384, payload.end())
        );
        dm.AsyncFinalizeTorrent(1U);

        bool finalized = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!finalized && std::chrono::steady_clock::now() < deadline) {
            for (const auto& c : dm.PopCompletions()) {
                if (const auto* fr = std::get_if<harbour::DiskFinalizeResult>(&c)) {
                    EXPECT_FALSE(fr->error.has_value());
                    finalized = true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_TRUE(finalized);
        EXPECT_FALSE(std::filesystem::exists(dl_dir / "sample.bin.!hb"));
        EXPECT_TRUE(std::filesystem::exists(dl_dir / "sample.bin"));
        EXPECT_EQ(std::filesystem::file_size(dl_dir / "sample.bin"), payload.size());
        dm.UnregisterTorrent(1U);
    }

    std::filesystem::remove_all(root);
}
