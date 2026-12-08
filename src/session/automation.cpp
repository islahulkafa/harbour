#include "session/automation.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iterator>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "torrent/torrent_meta.hpp"

namespace harbour {

namespace {

[[nodiscard]] bool IsTorrentFileName(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext == ".torrent";
}

[[nodiscard]] std::string QuoteWindowsArg(std::string_view val) {
    if (val.empty()) {
        return "\"\"";
    }
    const bool needs_quotes = val.find_first_of(" \t\"") != std::string_view::npos;
    if (!needs_quotes) {
        return std::string(val);
    }
    std::string out;
    out.reserve(val.size() + 4U);
    out.push_back('"');
    for (char c : val) {
        if (c == '"') {
            out += "\\\"";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

[[nodiscard]] std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0
    );
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed
    );
    return out;
}

} // namespace

bool BandwidthScheduler::IsScheduleActive(
    const AltSpeedSettings& cfg,
    int weekday_0_sun,
    int minute_of_day
) noexcept {
    if (!cfg.schedule_enabled) {
        return false;
    }
    if (cfg.days == ScheduleDays::Weekdays && (weekday_0_sun == 0 || weekday_0_sun == 6)) {
        return false;
    }
    if (cfg.days == ScheduleDays::Weekends && (weekday_0_sun >= 1 && weekday_0_sun <= 5)) {
        return false;
    }
    const int start = static_cast<int>(cfg.start_minute);
    const int end = static_cast<int>(cfg.end_minute);
    if (start == end) {
        return true;
    }
    if (start < end) {
        return minute_of_day >= start && minute_of_day < end;
    }
    return minute_of_day >= start || minute_of_day < end;
}

void BandwidthScheduler::Configure(const AltSpeedSettings& settings) noexcept {
    settings_ = settings;
    if (!settings_.schedule_enabled) {
        manual_override_ = false;
        has_last_scheduled_ = false;
        active_ = settings_.enabled;
    }
}

void BandwidthScheduler::SetManualOverride(bool enabled) noexcept {
    active_ = enabled;
    settings_.enabled = enabled;
    if (settings_.schedule_enabled) {
        manual_override_ = true;
    }
}

bool BandwidthScheduler::Evaluate(std::chrono::system_clock::time_point now) noexcept {
    const bool prev_active = active_;
    if (!settings_.schedule_enabled) {
        active_ = settings_.enabled;
        return active_ != prev_active;
    }

    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm local_tm{};
    localtime_s(&local_tm, &tt);
    const int minute_of_day = local_tm.tm_hour * 60 + local_tm.tm_min;
    const bool scheduled = IsScheduleActive(settings_, local_tm.tm_wday, minute_of_day);

    if (!has_last_scheduled_) {
        last_scheduled_ = scheduled;
        has_last_scheduled_ = true;
        if (!manual_override_) {
            active_ = scheduled;
        }
    } else if (scheduled != last_scheduled_) {
        last_scheduled_ = scheduled;
        manual_override_ = false;
        active_ = scheduled;
    } else if (!manual_override_) {
        active_ = scheduled;
    }

    return active_ != prev_active;
}

std::size_t WatchFolderScanner::ScanOnce(
    const std::vector<WatchFolderConfig>& folders,
    const AddTorrentFn& add_fn
) {
    if (!add_fn) {
        return 0U;
    }
    std::size_t ingested = 0U;
    std::error_code ec;
    for (const auto& wf : folders) {
        if (wf.watch_dir.empty() || !std::filesystem::exists(wf.watch_dir, ec) ||
            !std::filesystem::is_directory(wf.watch_dir, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(wf.watch_dir, ec)) {
            if (ec) {
                break;
            }
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const auto& path = entry.path();
            if (!IsTorrentFileName(path)) {
                continue;
            }
            std::ifstream in(path, std::ios::binary);
            if (!in) {
                continue;
            }
            std::vector<std::byte> bytes;
            in.seekg(0, std::ios::end);
            const auto sz = in.tellg();
            if (sz <= 0) {
                continue;
            }
            in.seekg(0, std::ios::beg);
            bytes.resize(static_cast<std::size_t>(sz));
            if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
                continue;
            }
            in.close();

            if (!ParseTorrentBytes(bytes).has_value()) {
                continue;
            }
            if (!add_fn(bytes, wf.save_path, wf.category)) {
                continue;
            }
            std::filesystem::path added_path = path;
            added_path += ".added";
            for (int suffix = 1; std::filesystem::exists(added_path, ec) && suffix < 1000; ++suffix) {
                added_path = path;
                added_path += ".added." + std::to_string(suffix);
            }
            std::filesystem::rename(path, added_path, ec);
            ++ingested;
        }
    }
    return ingested;
}

CompletionCommandRunner::CompletionCommandRunner() : pool_(1U) {}

CompletionCommandRunner::~CompletionCommandRunner() noexcept {
    stop_requested_.store(true, std::memory_order_relaxed);
    pool_.Shutdown();
}

std::string CompletionCommandRunner::ExpandCommandTemplate(
    std::string_view tmpl,
    const CompletionNotice& notice
) {
    std::string tags_joined;
    for (std::size_t i = 0; i < notice.tags.size(); ++i) {
        if (i > 0U) {
            tags_joined.push_back(',');
        }
        tags_joined += notice.tags[i];
    }

    std::string out;
    out.reserve(tmpl.size() + 64U);
    for (std::size_t i = 0; i < tmpl.size(); ++i) {
        if (tmpl[i] == '%' && i + 1U < tmpl.size()) {
            const char code = tmpl[i + 1U];
            if (code == 'N') {
                out += QuoteWindowsArg(notice.name);
                ++i;
                continue;
            }
            if (code == 'F') {
                out += QuoteWindowsArg(notice.content_path);
                ++i;
                continue;
            }
            if (code == 'D') {
                out += QuoteWindowsArg(notice.save_path);
                ++i;
                continue;
            }
            if (code == 'I') {
                out += notice.info_hash_hex;
                ++i;
                continue;
            }
            if (code == 'C') {
                out += QuoteWindowsArg(notice.category);
                ++i;
                continue;
            }
            if (code == 'L') {
                out += QuoteWindowsArg(tags_joined);
                ++i;
                continue;
            }
        }
        out.push_back(tmpl[i]);
    }
    return out;
}

void CompletionCommandRunner::RunAsync(
    std::string command_template,
    const CompletionNotice& notice
) {
    if (command_template.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }
    std::string expanded = ExpandCommandTemplate(command_template, notice);
    if (expanded.empty()) {
        return;
    }
    pool_.Enqueue([this, cmd = std::move(expanded)]() mutable {
        if (stop_requested_.load(std::memory_order_relaxed)) {
            return;
        }
        std::wstring wcmd = Utf8ToWide(cmd);
        if (wcmd.empty()) {
            return;
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(
                nullptr,
                wcmd.data(),
                nullptr,
                nullptr,
                FALSE,
                CREATE_NO_WINDOW,
                nullptr,
                nullptr,
                &si,
                &pi
            ) != FALSE) {
            WaitForSingleObject(pi.hProcess, 15000U);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    });
}

} // namespace harbour
