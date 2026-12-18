#pragma once

#include "session/session_log.hpp"
#include "session/snapshot.hpp"
#include "torrent/magnet_uri.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace harbour {

struct StartupLaunchConfig {
    bool portable{false};
    bool minimized{false};
    std::filesystem::path state_dir;
    std::filesystem::path download_dir;
    std::wstring instance_key;
    std::vector<std::string> args;
};

[[nodiscard]] inline StartupLaunchConfig
ResolveStartupConfig(std::span<const std::string> args, const std::filesystem::path& exe_dir,
                     bool portable_flag, const std::filesystem::path& local,
                     const std::filesystem::path& profile) {
    StartupLaunchConfig cfg;
    cfg.portable = portable_flag;
    for (const auto& arg : args) {
        if (arg == "--portable") {
            cfg.portable = true;
        } else if (arg == "--minimized") {
            cfg.minimized = true;
        } else if (arg.starts_with("magnet:") || arg.ends_with(".torrent")) {
            cfg.args.push_back(arg);
        }
    }
    if (cfg.portable) {
        cfg.state_dir = exe_dir / "state";
        cfg.download_dir = exe_dir / "downloads";
        std::uint64_t hash = 14695981039346656037ULL;
        for (wchar_t ch : exe_dir.lexically_normal().generic_wstring()) {
            hash = (hash ^ std::towlower(ch)) * 1099511628211ULL;
        }
        cfg.instance_key = L".Portable." + std::to_wstring(hash);
    } else {
        cfg.state_dir = local.empty() ? "state" : local / "Harbour" / "state";
        cfg.download_dir = profile.empty() ? "downloads" : profile / "Downloads";
    }
    return cfg;
}

[[nodiscard]] inline std::string ExtractClipboardMagnetUri(std::string_view text) {
    constexpr std::string_view space = " \t\r\n";
    const auto first = text.find_first_not_of(space);
    if (first == text.npos) {
        return {};
    }
    text = text.substr(first, text.find_last_not_of(space) - first + 1);
    if (!text.starts_with("magnet:?") || text.find_first_of(space) != text.npos ||
        !ParseMagnetUri(text)) {
        return {};
    }
    return std::string(text);
}

struct DiskSpaceStatus {
    std::string text;
    bool low_space{false};
};

[[nodiscard]] inline DiskSpaceStatus
FormatDiskSpaceStatus(std::uint64_t required_bytes, std::optional<std::uint64_t> free_bytes) {
    if (!free_bytes.has_value()) {
        return DiskSpaceStatus{"Free space: unavailable", false};
    }
    if (required_bytes > 0ULL && required_bytes > *free_bytes) {
        return DiskSpaceStatus{"Free space: " + FormatBytes(*free_bytes) + " (needs " +
                                   FormatBytes(required_bytes) + ")",
                               true};
    }
    return DiskSpaceStatus{"Free space: " + FormatBytes(*free_bytes), false};
}

[[nodiscard]] inline std::string RedactSensitiveText(std::string_view input) {
    static constexpr std::string_view kKeys[] = {"apikey=", "api_key=", "password=", "token="};
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0U;
    while (i < input.size()) {
        bool matched = false;
        for (std::string_view key : kKeys) {
            if (i + key.size() <= input.size()) {
                bool eq = true;
                for (std::size_t k = 0U; k < key.size(); ++k) {
                    if (std::tolower(static_cast<unsigned char>(input[i + k])) != key[k]) {
                        eq = false;
                        break;
                    }
                }
                if (eq) {
                    out.append(input.substr(i, key.size()));
                    out.append("[REDACTED]");
                    i += key.size();
                    while (i < input.size() && input[i] != '&' && input[i] != ' ' &&
                           input[i] != '\t' && input[i] != '\r' && input[i] != '\n' &&
                           input[i] != ')' && input[i] != '"') {
                        ++i;
                    }
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            out.push_back(input[i++]);
        }
    }
    return out;
}

[[nodiscard]] inline std::string FormatRedactedCrashLogTail(std::span<const LogEntry> entries,
                                                            std::size_t max_entries = 64U) {
    const std::size_t start = entries.size() > max_entries ? entries.size() - max_entries : 0U;
    std::string out;
    for (std::size_t i = start; i < entries.size(); ++i) {
        const auto& e = entries[i];
        const char* lvl = "INFO";
        if (e.level == LogLevel::Warning) {
            lvl = "WARN";
        } else if (e.level == LogLevel::Error) {
            lvl = "ERR";
        }
        out += "[";
        out += std::to_string(e.timestamp_sec);
        out += "] [";
        out += lvl;
        out += "] ";
        out += RedactSensitiveText(e.message);
        out += "\r\n";
    }
    return out;
}

enum class PeerSortColumn : std::uint8_t {
    Address = 0,
    Connection = 1,
    Flags = 2,
    Client = 3,
    DownSpeed = 4,
    UpSpeed = 5,
    Progress = 6
};

enum class TrackerSortColumn : std::uint8_t { Url = 0, Status = 1, Seeds = 2, Completed = 3 };

[[nodiscard]] inline int CompareAsciiCaseInsensitive(std::string_view a,
                                                     std::string_view b) noexcept {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0U; i < n; ++i) {
        const unsigned char ca =
            static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb =
            static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
    }
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    return 0;
}

[[nodiscard]] inline bool ContainsAsciiCaseInsensitive(std::string_view haystack,
                                                       std::string_view needle) noexcept {
    const auto lower = [](unsigned char c) noexcept {
        return static_cast<unsigned char>(std::tolower(c));
    };
    return !std::ranges::search(haystack, needle, std::ranges::equal_to{}, lower, lower).empty();
}

[[nodiscard]] inline std::vector<std::size_t> SortPeerIndices(std::span<const PeerSnapshot> peers,
                                                              PeerSortColumn col, bool ascending) {
    std::vector<std::size_t> order(peers.size());
    for (std::size_t i = 0U; i < peers.size(); ++i) {
        order[i] = i;
    }
    std::ranges::stable_sort(order, [&](std::size_t ia, std::size_t ib) {
        const auto& a = peers[ia];
        const auto& b = peers[ib];
        int cmp = 0;
        switch (col) {
        case PeerSortColumn::Address:
            cmp = CompareAsciiCaseInsensitive(a.address, b.address);
            break;
        case PeerSortColumn::Connection:
            cmp = static_cast<int>(a.transport) - static_cast<int>(b.transport);
            break;
        case PeerSortColumn::Flags: {
            const std::string fa = FormatPeerFlags(
                PeerFlagsInput{a.am_interested, a.choked_by_peer, a.peer_interested, a.choking_peer,
                               a.encrypted, a.transport == TransportKind::Utp, a.incoming,
                               a.snubbed, a.supports_v2, a.supports_holepunch, a.upload_only});
            const std::string fb = FormatPeerFlags(
                PeerFlagsInput{b.am_interested, b.choked_by_peer, b.peer_interested, b.choking_peer,
                               b.encrypted, b.transport == TransportKind::Utp, b.incoming,
                               b.snubbed, b.supports_v2, b.supports_holepunch, b.upload_only});
            cmp = CompareAsciiCaseInsensitive(fa, fb);
            break;
        }
        case PeerSortColumn::Client:
            cmp = CompareAsciiCaseInsensitive(a.client, b.client);
            break;
        case PeerSortColumn::DownSpeed:
            if (a.download_bps != b.download_bps) {
                cmp = a.download_bps < b.download_bps ? -1 : 1;
            } else if (a.upload_bps != b.upload_bps) {
                cmp = a.upload_bps < b.upload_bps ? -1 : 1;
            }
            break;
        case PeerSortColumn::UpSpeed:
            if (a.upload_bps != b.upload_bps) {
                cmp = a.upload_bps < b.upload_bps ? -1 : 1;
            } else if (a.download_bps != b.download_bps) {
                cmp = a.download_bps < b.download_bps ? -1 : 1;
            }
            break;
        case PeerSortColumn::Progress:
            if (a.progress != b.progress) {
                cmp = a.progress < b.progress ? -1 : 1;
            }
            break;
        }
        if (cmp == 0) {
            cmp = CompareAsciiCaseInsensitive(a.address, b.address);
            if (cmp != 0) {
                return cmp < 0;
            }
            return ia < ib;
        }
        return ascending ? (cmp < 0) : (cmp > 0);
    });
    return order;
}

[[nodiscard]] inline std::vector<std::size_t>
SortTrackerIndices(std::span<const TrackerSnapshot> trackers, std::optional<TrackerSortColumn> col,
                   bool ascending) {
    std::vector<std::size_t> order(trackers.size());
    for (std::size_t i = 0U; i < trackers.size(); ++i) {
        order[i] = i;
    }
    if (!col.has_value()) {
        return order;
    }
    std::ranges::stable_sort(order, [&](std::size_t ia, std::size_t ib) {
        const auto& a = trackers[ia];
        const auto& b = trackers[ib];
        int cmp = 0;
        switch (*col) {
        case TrackerSortColumn::Url:
            cmp = CompareAsciiCaseInsensitive(a.url, b.url);
            break;
        case TrackerSortColumn::Status:
            cmp = CompareAsciiCaseInsensitive(a.status, b.status);
            break;
        case TrackerSortColumn::Seeds:
            if (a.seeders != b.seeders) {
                cmp = a.seeders < b.seeders ? -1 : 1;
            } else if (a.leechers != b.leechers) {
                cmp = a.leechers < b.leechers ? -1 : 1;
            }
            break;
        case TrackerSortColumn::Completed:
            if (a.completed != b.completed) {
                cmp = a.completed < b.completed ? -1 : 1;
            }
            break;
        }
        if (cmp == 0) {
            return ia < ib;
        }
        return ascending ? (cmp < 0) : (cmp > 0);
    });
    return order;
}

enum class WebSeedSortColumn : std::size_t { Url = 0, Status, DownSpeed };

[[nodiscard]] inline std::vector<std::size_t>
SortWebSeedIndices(std::span<const WebSeedSnapshot> web_seeds, WebSeedSortColumn col,
                   bool ascending) {
    std::vector<std::size_t> order(web_seeds.size());
    for (std::size_t i = 0U; i < web_seeds.size(); ++i) {
        order[i] = i;
    }
    std::ranges::stable_sort(order, [&](std::size_t ia, std::size_t ib) {
        const auto& a = web_seeds[ia];
        const auto& b = web_seeds[ib];
        int cmp = 0;
        switch (col) {
        case WebSeedSortColumn::Url:
            cmp = CompareAsciiCaseInsensitive(a.url, b.url);
            break;
        case WebSeedSortColumn::Status:
            cmp = CompareAsciiCaseInsensitive(a.status, b.status);
            break;
        case WebSeedSortColumn::DownSpeed:
            if (a.download_bps != b.download_bps) {
                cmp = a.download_bps < b.download_bps ? -1 : 1;
            }
            break;
        }
        if (cmp == 0) {
            return ia < ib;
        }
        return ascending ? (cmp < 0) : (cmp > 0);
    });
    return order;
}

[[nodiscard]] inline double ShareRatioSortValue(std::uint64_t uploaded,
                                                std::uint64_t verified) noexcept {
    if (verified == 0ULL) {
        return uploaded == 0ULL ? 0.0 : 1e12 + static_cast<double>(uploaded);
    }
    return static_cast<double>(uploaded) / static_cast<double>(verified);
}

[[nodiscard]] inline bool HasTorrentExtension(const std::filesystem::path& path) {
    return CompareAsciiCaseInsensitive(path.extension().string(), ".torrent") == 0;
}

struct ClassifiedDropPaths {
    std::vector<std::filesystem::path> torrent_files;
    std::optional<std::filesystem::path> create_source;
};

[[nodiscard]] inline ClassifiedDropPaths
ClassifyDroppedPaths(std::span<const std::filesystem::path> paths) {
    ClassifiedDropPaths out;
    for (const auto& p : paths) {
        if (p.empty()) {
            continue;
        }
        if (HasTorrentExtension(p)) {
            out.torrent_files.push_back(p);
        } else if (!out.create_source.has_value()) {
            out.create_source = p;
        }
    }
    if (!out.torrent_files.empty()) {
        out.create_source.reset();
    }
    return out;
}

[[nodiscard]] inline std::pair<std::size_t, std::size_t>
ComputeAnchorSelectionRange(std::size_t anchor_idx, std::size_t focus_idx) noexcept {
    return {std::min(anchor_idx, focus_idx), std::max(anchor_idx, focus_idx)};
}

template <typename BoolRange>
[[nodiscard]] inline std::optional<std::size_t>
StepSelectableIndex(const BoolRange& selectable, std::optional<std::size_t> current,
                    int delta) noexcept {
    const std::size_t n = selectable.size();
    if (n == 0U || delta == 0) {
        return current;
    }
    const std::size_t step = (delta > 0) ? 1U : (n - 1U);
    std::size_t idx = 0U;
    if (current.has_value() && *current < n) {
        idx = (*current + step) % n;
    } else if (delta < 0) {
        idx = n - 1U;
    }
    for (std::size_t checked = 0U; checked < n; ++checked) {
        if (selectable[idx]) {
            return idx;
        }
        idx = (idx + step) % n;
    }
    return std::nullopt;
}

[[nodiscard]] inline bool IsTrackerErrorStatus(std::string_view status) noexcept {
    return ContainsAsciiCaseInsensitive(status, "error") ||
           ContainsAsciiCaseInsensitive(status, "fail");
}

} // namespace harbour
