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
#include "platform/crash_handler.hpp"
#include "platform/dpapi.hpp"
#include "platform/file.hpp"
#include "session/automation.hpp"
#include "session/session_log.hpp"
#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_creator.hpp"
#include "torrent/torrent_meta.hpp"
#include "ui/layout/desktop_helpers.hpp"
#include "ui/layout/widget_state.hpp"

TEST(DesktopTest, PortableInstancesStripLaunchFlagsAndScopePaths) {
    const std::vector<std::string> args{"--portable", "--minimized", "--other", "x.torrent"};
    const auto cfg = harbour::ResolveStartupConfig(args, L"C:/App", false, {}, {});
    EXPECT_EQ(cfg.args, std::vector<std::string>{"x.torrent"});
    EXPECT_TRUE(cfg.minimized);
    EXPECT_EQ(cfg.state_dir, L"C:/App/state");
    EXPECT_EQ(cfg.download_dir, L"C:/App/downloads");
    EXPECT_EQ(cfg.instance_key,
              harbour::ResolveStartupConfig({}, L"c:/app", true, {}, {}).instance_key);
    EXPECT_NE(cfg.instance_key,
              harbour::ResolveStartupConfig({}, L"C:/Other", true, {}, {}).instance_key);
    const auto installed =
        harbour::ResolveStartupConfig({}, L"C:/App", false, L"C:/Local", L"C:/User");
    EXPECT_EQ(installed.state_dir, L"C:/Local/Harbour/state");
    EXPECT_EQ(installed.download_dir, L"C:/User/Downloads");
    EXPECT_TRUE(installed.instance_key.empty());
}

TEST(DesktopTest, ClipboardAcceptsOnlySingleValidMagnets) {
    const std::string uri = "magnet:?xt=urn:btih:" + std::string(40, 'a');
    EXPECT_EQ(harbour::ExtractClipboardMagnetUri(" \t" + uri + "\r\n"), uri);
    EXPECT_TRUE(harbour::ExtractClipboardMagnetUri(uri + "\nextra").empty());
    EXPECT_TRUE(harbour::ExtractClipboardMagnetUri("magnet:?xt=invalid").empty());
    harbour::SessionSettings settings;
    EXPECT_FALSE(settings.clipboard_magnet_watcher);
    EXPECT_FALSE(settings.check_for_updates_on_startup);
    EXPECT_FALSE(settings.anonymous_mode);
    settings.clipboard_magnet_watcher = true;
    settings.check_for_updates_on_startup = true;
    settings.anonymous_mode = true;
    auto loaded = harbour::DecodeSettings(harbour::EncodeSettings(settings));
    ASSERT_TRUE(loaded);
    EXPECT_TRUE(loaded->clipboard_magnet_watcher);
    EXPECT_TRUE(loaded->check_for_updates_on_startup);
    EXPECT_TRUE(loaded->anonymous_mode);
}

TEST(SecurityHardeningTest, DpapiProtectsAndRejectsWrongPurposeOrCorruptedBlob) {
    const auto enc = harbour::ProtectUserSecret("s3cr3t-pass!", "harbour.proxy_pass");
    ASSERT_TRUE(enc.has_value());
    EXPECT_FALSE(enc->empty());

    const auto dec = harbour::UnprotectUserSecret(*enc, "harbour.proxy_pass");
    ASSERT_TRUE(dec.has_value());
    EXPECT_EQ(*dec, "s3cr3t-pass!");

    EXPECT_FALSE(harbour::UnprotectUserSecret(*enc, "harbour.other_purpose").has_value());

    auto tampered = *enc;
    tampered[tampered.size() / 2U] ^= std::byte{0xFF};
    EXPECT_FALSE(harbour::UnprotectUserSecret(tampered, "harbour.proxy_pass").has_value());
}

TEST(SecurityHardeningTest, SettingsEncryptsProxyPasswordAndRecoversOnFailure) {
    harbour::SessionSettings settings;
    settings.listen_port = 55112U;
    settings.proxy.password = "my-socks-secret";

    const auto encoded = harbour::EncodeSettings(settings);
    const std::string_view wire(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    EXPECT_EQ(wire.find("my-socks-secret"), std::string_view::npos);
    EXPECT_NE(wire.find("proxy_pass_dpapi"), std::string_view::npos);
    EXPECT_EQ(wire.find("10:proxy_pass"), std::string_view::npos);

    bool decrypt_failed = true;
    const auto decoded = harbour::DecodeSettings(encoded, &decrypt_failed);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_FALSE(decrypt_failed);
    EXPECT_EQ(decoded->proxy.password, "my-socks-secret");

    constexpr std::string_view legacy_valid = "d11:listen_porti51413e10:proxy_pass9:oldsecrete";
    bool legacy_failed = true;
    const auto legacy_dec =
        harbour::DecodeSettings(std::as_bytes(std::span(legacy_valid)), &legacy_failed);
    ASSERT_TRUE(legacy_dec.has_value());
    EXPECT_FALSE(legacy_failed);
    EXPECT_EQ(legacy_dec->proxy.password, "oldsecret");

    constexpr std::string_view bad_dpapi = "d11:listen_porti52222e16:proxy_pass_dpapi4:xxxxe";
    bool bad_failed = false;
    const auto bad_dec = harbour::DecodeSettings(std::as_bytes(std::span(bad_dpapi)), &bad_failed);
    ASSERT_TRUE(bad_dec.has_value());
    EXPECT_TRUE(bad_failed);
    EXPECT_EQ(bad_dec->listen_port, 52222U);
    EXPECT_TRUE(bad_dec->proxy.password.empty());
}

TEST(CrashHandlerTest, PrunesOldDumpsConsumesMarkerAndRedactsLogs) {
    const auto dir = std::filesystem::temp_directory_path() / "harbour_crash_unit_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto crashes = dir / "crashes";
    std::filesystem::create_directories(crashes, ec);

    for (int i = 1; i <= 7; ++i) {
        const std::string stem = std::format("harbour-20261214-07000{}-pid100", i);
        std::ofstream(crashes / (stem + ".dmp")) << "dmp";
        std::ofstream(crashes / (stem + ".log")) << "log";
    }
    harbour::PruneCrashDirectory(crashes, 5U);
    int dmp_count = 0;
    for (const auto& e : std::filesystem::directory_iterator(crashes)) {
        if (e.path().extension() == ".dmp") {
            ++dmp_count;
        }
    }
    EXPECT_EQ(dmp_count, 5);
    EXPECT_FALSE(std::filesystem::exists(crashes / "harbour-20261214-070001-pid100.dmp"));
    EXPECT_FALSE(std::filesystem::exists(crashes / "harbour-20261214-070002-pid100.log"));
    EXPECT_TRUE(std::filesystem::exists(crashes / "harbour-20261214-070007-pid100.dmp"));

    {
        std::ofstream m(crashes / "last_crash.marker");
        m << (crashes / "harbour-20261214-070007-pid100.dmp").string() << "\n"
          << (crashes / "harbour-20261214-070007-pid100.log").string() << "\n";
    }
    const auto notice = harbour::ConsumeNewCrashNotice(dir);
    ASSERT_TRUE(notice.has_value());
    EXPECT_EQ(notice->dump_path.filename(), "harbour-20261214-070007-pid100.dmp");
    EXPECT_FALSE(harbour::ConsumeNewCrashNotice(dir).has_value());

    const std::array<harbour::LogEntry, 1> logs{
        harbour::LogEntry{1U, 1000, harbour::LogLevel::Warning, harbour::LogCategory::Network,
                          "GET https://idx.example/api?t=search&apikey=TOPSECRET123&q=test"}};
    const std::string tail = harbour::FormatRedactedCrashLogTail(logs);
    EXPECT_EQ(tail.find("TOPSECRET123"), std::string::npos);
    EXPECT_NE(tail.find("apikey=[REDACTED]"), std::string::npos);

    std::filesystem::remove_all(dir, ec);
}

TEST(StorageTest, QueriesDiskSpaceForMissingNestedDirAndFormatsWarning) {
    const auto missing = std::filesystem::temp_directory_path() / "harbour_nonexistent_a" / "b";
    const auto info = harbour::QueryDiskSpace(missing);
    ASSERT_TRUE(info.has_value());
    EXPECT_GT(info->total_bytes, 0ULL);

    const auto ok = harbour::FormatDiskSpaceStatus(500ULL, 1000ULL);
    EXPECT_FALSE(ok.low_space);
    const auto tight = harbour::FormatDiskSpaceStatus(2000ULL, 1000ULL);
    EXPECT_TRUE(tight.low_space);
    EXPECT_NE(tight.text.find("needs"), std::string::npos);
}

namespace {

TEST(DesktopTest, AggregatesOnlyActiveBytes) {
    using namespace harbour;
    const TaskbarTorrentProgressInput rows[]{{true, false, false, false, 5, 10},
                                             {true, false, false, false, 10, 90},
                                             {false, true, false, false, 90, 100}};
    const auto active = ComputeTaskbarProgress(rows);
    EXPECT_EQ(active.completed, 15U);
    EXPECT_EQ(active.total, 100U);
    const TaskbarTorrentProgressInput error{false, false, true, true, 0, 0};
    const auto failed = ComputeTaskbarProgress(std::span(&error, 1));
    EXPECT_EQ(failed.mode, TaskbarProgressMode::Error);
    EXPECT_EQ(failed.completed, 1U);
    EXPECT_EQ(failed.total, 1U);
}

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
        "hook.exe --name %N --file %F --dir %D --hash %I --cat %C --tags %L", notice);
    EXPECT_EQ(cmd,
              "hook.exe --name \"Ubuntu Desktop ISO\" --file \"C:\\Downloads\\Ubuntu Desktop ISO\" "
              "--dir C:\\Downloads --hash 0123456789abcdef0123456789abcdef01234567 "
              "--cat \"Linux ISOs\" --tags fast,lts");
}

TEST(AutomationUnitTest, RoundTripsAutomationSettingsAndResumeOverrides) {
    harbour::SessionSettings s;
    s.watch_folders.push_back(harbour::WatchFolderConfig{
        .watch_dir = "C:\\Watch\\ISO", .category = "Linux", .save_path = "C:\\ISO"});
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
    s.storage_staging.preallocate_files = true;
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

    r.completion_mode_override = 2U;
    r.completion_pending = true;
    const auto renc = harbour::EncodeResumeData(r);
    const auto rdec = harbour::DecodeResumeData(renc);
    ASSERT_TRUE(rdec.has_value());
    EXPECT_DOUBLE_EQ(rdec->seed_ratio_override, 2.5);
    EXPECT_EQ(rdec->seed_time_override_minutes, 120);
    EXPECT_EQ(rdec->completion_mode_override, 2U);
    EXPECT_TRUE(rdec->completion_pending);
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
        out.write(reinterpret_cast<const char*>(payload.data()),
                  static_cast<std::streamsize>(payload.size()));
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
        dm.AsyncWriteBlock(1U, 0U, 0U,
                           std::vector<std::byte>(payload.begin(), payload.begin() + 16384));
        dm.AsyncWriteBlock(1U, 1U, 0U,
                           std::vector<std::byte>(payload.begin() + 16384, payload.end()));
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

TEST(AutomationUnitTest, DiskManagerPreallocatesNonSkippedNonPadFiles) {
    const auto root = std::filesystem::temp_directory_path() / "harbour_prealloc_unit";
    const auto dl_dir = root / "dl";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(dl_dir);

    {
        auto direct = harbour::NativeFile::OpenReadWrite(root / "direct.bin", true);
        ASSERT_TRUE(direct.has_value());
        ASSERT_TRUE(direct->Preallocate(32768U).has_value());
        auto sz = direct->Size();
        ASSERT_TRUE(sz.has_value());
        EXPECT_EQ(*sz, 32768U);
    }

    harbour::TorrentMeta meta{};
    meta.name = "multi";
    meta.piece_length = 16384U;
    meta.total_length = 24576U;
    {
        harbour::TorrentFileEntry f{};
        f.relative_path = "keep.bin";
        f.length = 16384U;
        f.offset = 0U;
        f.is_pad = false;
        meta.files.push_back(std::move(f));
    }
    {
        harbour::TorrentFileEntry f{};
        f.relative_path = ".pad/4096";
        f.length = 4096U;
        f.offset = 16384U;
        f.is_pad = true;
        meta.files.push_back(std::move(f));
    }
    {
        harbour::TorrentFileEntry f{};
        f.relative_path = "skip.bin";
        f.length = 4096U;
        f.offset = 20480U;
        f.is_pad = false;
        meta.files.push_back(std::move(f));
    }
    meta.piece_hashes.resize(2U);

    {
        harbour::DiskManager dm(1U, 1024U * 1024U, {});
        const std::vector<harbour::FilePriority> prios{
            harbour::FilePriority::Normal,
            harbour::FilePriority::Normal,
            harbour::FilePriority::Skip,
        };
        ASSERT_TRUE(dm.RegisterTorrent(7U, meta, dl_dir, prios, false, true).has_value());
        dm.AsyncFlushTorrent(7U);

        bool flushed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flushed && std::chrono::steady_clock::now() < deadline) {
            for (const auto& c : dm.PopCompletions()) {
                if (std::holds_alternative<harbour::DiskFlushResult>(c)) {
                    flushed = true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_TRUE(flushed);
        ASSERT_TRUE(std::filesystem::exists(dl_dir / "keep.bin"));
        EXPECT_EQ(std::filesystem::file_size(dl_dir / "keep.bin"), 16384U);
        EXPECT_FALSE(std::filesystem::exists(dl_dir / ".pad/4096"));
        EXPECT_FALSE(std::filesystem::exists(dl_dir / "skip.bin"));
        dm.UnregisterTorrent(7U);
    }

    // Re-running registration with preallocate enabled is idempotent.
    {
        harbour::DiskManager dm(1U, 1024U * 1024U, {});
        const std::vector<harbour::FilePriority> prios{
            harbour::FilePriority::Normal,
            harbour::FilePriority::Normal,
            harbour::FilePriority::Skip,
        };
        ASSERT_TRUE(dm.RegisterTorrent(8U, meta, dl_dir, prios, false, true).has_value());
        dm.AsyncFlushTorrent(8U);
        bool flushed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flushed && std::chrono::steady_clock::now() < deadline) {
            for (const auto& c : dm.PopCompletions()) {
                if (std::holds_alternative<harbour::DiskFlushResult>(c)) {
                    flushed = true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_TRUE(flushed);
        EXPECT_EQ(std::filesystem::file_size(dl_dir / "keep.bin"), 16384U);
        EXPECT_FALSE(std::filesystem::exists(dl_dir / ".pad/4096"));
        EXPECT_FALSE(std::filesystem::exists(dl_dir / "skip.bin"));
        dm.UnregisterTorrent(8U);
    }

    // Preallocation disabled does not eagerly materialize files.
    const auto sparse_dir = root / "sparse_dl";
    std::filesystem::create_directories(sparse_dir);
    {
        harbour::DiskManager dm(1U, 1024U * 1024U, {});
        const std::vector<harbour::FilePriority> prios{
            harbour::FilePriority::Normal,
            harbour::FilePriority::Normal,
            harbour::FilePriority::Skip,
        };
        ASSERT_TRUE(dm.RegisterTorrent(9U, meta, sparse_dir, prios, false, false).has_value());
        dm.AsyncFlushTorrent(9U);
        bool flushed = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flushed && std::chrono::steady_clock::now() < deadline) {
            for (const auto& c : dm.PopCompletions()) {
                if (std::holds_alternative<harbour::DiskFlushResult>(c)) {
                    flushed = true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_TRUE(flushed);
        EXPECT_FALSE(std::filesystem::exists(sparse_dir / "keep.bin"));
        EXPECT_FALSE(std::filesystem::exists(sparse_dir / ".pad/4096"));
        EXPECT_FALSE(std::filesystem::exists(sparse_dir / "skip.bin"));
        dm.UnregisterTorrent(9U);
    }

    std::filesystem::remove_all(root);
}

TEST(AutomationUnitTest, PersistsCompletionAndSeedLimitPolicies) {
    harbour::SessionSettings settings;
    settings.pause_on_complete = true;
    settings.seed_limit_action = harbour::SeedLimitAction::RemoveTorrent;
    const auto decoded = harbour::DecodeSettings(harbour::EncodeSettings(settings));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->pause_on_complete);
    EXPECT_EQ(decoded->seed_limit_action, harbour::SeedLimitAction::RemoveTorrent);
}
