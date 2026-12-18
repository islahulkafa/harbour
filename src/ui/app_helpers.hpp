#pragma once

#include "session/snapshot.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/layout/theme.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour::ui_detail {

inline constexpr float kTableHeaderH = 24.0F;
inline constexpr float kTableRowH = 24.0F;
inline constexpr std::array<std::string_view, kTableColumnCount> kTableHeaders{
    "#",        "Name",         "Size",         "Progress", "Status",   "Seeds",
    "Peers",    "Down Speed",   "Up Speed",     "ETA",      "Ratio",    "Category",
    "Added On", "Completed On", "Availability", "Tags",     "Save Path"};

enum class ContextAction : int {
    Resume = 1,
    Pause = 2,
    ForceRecheck = 3,
    ForceReannounce = 4,
    ToggleSequential = 5,
    MoveStorage = 6,
    OpenSaveFolder = 7,
    CopyMagnetLink = 8,
    CopyInfoHash = 9,
    Remove = 10,
    RemoveDeleteData = 11,
    TorrentOptions = 12,
    ToggleFirstLast = 13,
    ToggleSuperSeeding = 14,
    RenameTorrent = 15,
    ExportTorrent = 16,
    ForceScrape = 17,
    ToggleAutoTmm = 18,
    MoveQueueTop = 20,
    MoveQueueUp = 21,
    MoveQueueDown = 22,
    MoveQueueBottom = 23,
    ToggleColumnBase = 100,
    ToggleColumnLast = 116,
    ResetColumnWidths = 120,
    CategoryNone = 200,
    CategoryBase = 201,
    TagBase = 300,
    BanPeerIp = 400,
    CopyPeerIp = 401,
    RenameFile = 410,
    ExpandAllContent = 411,
    CollapseAllContent = 412,
    OpenContentFile = 413,
    RevealContentFile = 414,
    CopyTrackerUrl = 420,
    CopyAllTrackerUrls = 421,
    RemoveTracker = 422,
    EditTrackers = 423,
    CopyWebSeedUrl = 430,
    CopyAllWebSeedUrls = 431,
    RemoveWebSeed = 432,
    EditWebSeeds = 433,
    FileAddTorrent = 500,
    FileAddMagnet = 501,
    FileCreateTorrent = 502,
    FileExit = 503,
    ViewSidebar = 510,
    ViewInspector = 511,
    ViewExecutionLog = 512,
    ViewStatistics = 513,
    OpenSettings = 520,
    OpenAbout = 530,
    OpenCrashDumpsFolder = 531,
    CheckForUpdates = 532,
    OpenRssDownloader = 535,
    OpenSearch = 536,
    ToggleAltSpeed = 540,
    SetDlLimitBase = 550,
    SetUlLimitBase = 560,
    OpenSpeedSettings = 570,
    PostDlBase = 580,
};

[[nodiscard]] inline std::wstring ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

[[nodiscard]] inline bool ContainsCaseInsensitive(std::string_view haystack,
                                                  std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    auto it = std::search(
        haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    return it != haystack.end();
}

[[nodiscard]] inline std::string_view TorrentStateText(TorrentState st) noexcept {
    switch (st) {
    case TorrentState::Checking:
        return "Checking";
    case TorrentState::FetchingMetadata:
        return "Metadata";
    case TorrentState::Downloading:
        return "Downloading";
    case TorrentState::Seeding:
        return "Seeding";
    case TorrentState::Queued:
        return "Queued";
    case TorrentState::Paused:
        return "Paused";
    case TorrentState::Error:
        return "Error";
    }
    return "Unknown";
}

[[nodiscard]] inline std::string_view PriorityText(FilePriority p) noexcept {
    switch (p) {
    case FilePriority::Skip:
        return "Skip";
    case FilePriority::Low:
        return "Low";
    case FilePriority::Normal:
        return "Normal";
    case FilePriority::High:
        return "High";
    }
    return "Normal";
}

[[nodiscard]] inline ColorRgba StateAccentColor(TorrentState st,
                                                const ThemePalette& palette) noexcept {
    switch (st) {
    case TorrentState::Downloading:
        return palette.status_downloading;
    case TorrentState::FetchingMetadata:
    case TorrentState::Checking:
    case TorrentState::Queued:
        return palette.status_warning;
    case TorrentState::Seeding:
        return palette.status_seeding;
    case TorrentState::Paused:
        return palette.status_paused;
    case TorrentState::Error:
        return palette.status_error;
    }
    return palette.accent_primary;
}

[[nodiscard]] inline ColorRgba StateProgressColor(TorrentState st,
                                                  const ThemePalette& palette) noexcept {
    switch (st) {
    case TorrentState::Downloading:
        return palette.progress_downloading;
    case TorrentState::FetchingMetadata:
    case TorrentState::Checking:
    case TorrentState::Queued:
        return palette.progress_warning;
    case TorrentState::Seeding:
        return palette.progress_seeding;
    case TorrentState::Paused:
        return palette.progress_paused;
    case TorrentState::Error:
        return palette.progress_error;
    }
    return palette.progress_seeding;
}

[[nodiscard]] inline std::string ExtractTrackerHost(std::string_view url) {
    const std::size_t scheme = url.find("://");
    std::string_view rest = (scheme == std::string_view::npos) ? url : url.substr(scheme + 3U);
    const std::size_t slash = rest.find('/');
    if (slash != std::string_view::npos) {
        rest = rest.substr(0, slash);
    }
    if (!rest.empty() && rest.front() == '[') {
        const std::size_t rb = rest.find(']');
        if (rb != std::string_view::npos) {
            return std::string(rest.substr(0, rb + 1U));
        }
    }
    const std::size_t colon = rest.rfind(':');
    if (colon != std::string_view::npos) {
        rest = rest.substr(0, colon);
    }
    return std::string(rest);
}

[[nodiscard]] inline bool IsTorrentStalled(const TorrentSnapshot& t) noexcept {
    return (t.state == TorrentState::Downloading || t.state == TorrentState::Seeding) &&
           t.download_bps <= 1.0 && t.upload_bps <= 1.0;
}

} // namespace harbour::ui_detail
