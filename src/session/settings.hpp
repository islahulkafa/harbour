#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

enum class EncryptionPolicy : std::uint8_t { Disable = 0, Prefer = 1, Require = 2 };

enum class ThemeMode : std::uint8_t { System = 0, Dark = 1, Light = 2 };

enum class TransportMode : std::uint8_t { PreferUtp = 0, TcpOnly = 1, UtpOnly = 2 };

enum class ProxyType : std::uint8_t { Socks5 = 0, Http = 1 };

struct ProxySettings {
    bool enabled{false};
    ProxyType type{ProxyType::Socks5};
    std::string host;
    std::uint16_t port{1080};
    std::string username;
    std::string password;
    bool strict_leak_guard{true};

    [[nodiscard]] bool operator==(const ProxySettings&) const = default;
};

struct IpFilterSettings {
    bool enabled{false};
    std::filesystem::path file_path;
    bool filter_trackers{false};

    [[nodiscard]] bool operator==(const IpFilterSettings&) const = default;
};

struct CategoryConfig {
    std::string name;
    std::filesystem::path save_path;

    [[nodiscard]] bool operator==(const CategoryConfig&) const = default;
};

struct QueueSettings {
    bool enabled{false};
    std::uint32_t max_active_downloads{3};
    std::uint32_t max_active_seeds{3};
    std::uint32_t max_active_total{5};

    [[nodiscard]] bool operator==(const QueueSettings&) const = default;
};

struct WatchFolderConfig {
    std::filesystem::path watch_dir;
    std::string category;
    std::filesystem::path save_path;

    [[nodiscard]] bool operator==(const WatchFolderConfig&) const = default;
};

enum class ScheduleDays : std::uint8_t { EveryDay = 0, Weekdays = 1, Weekends = 2 };

struct AltSpeedSettings {
    bool enabled{false};
    std::uint64_t download_limit_bps{256ULL * 1024ULL};
    std::uint64_t upload_limit_bps{64ULL * 1024ULL};
    bool schedule_enabled{false};
    std::uint16_t start_minute{480};
    std::uint16_t end_minute{1380};
    ScheduleDays days{ScheduleDays::EveryDay};

    [[nodiscard]] bool operator==(const AltSpeedSettings&) const = default;
};

struct StorageStagingSettings {
    bool use_incomplete_dir{false};
    std::filesystem::path incomplete_dir;
    bool append_incomplete_ext{false};
    bool preallocate_files{false};

    [[nodiscard]] bool operator==(const StorageStagingSettings&) const = default;
};

struct CompletionHookSettings {
    bool notify_on_complete{true};
    bool run_external_command{false};
    std::string command_template;

    [[nodiscard]] bool operator==(const CompletionHookSettings&) const = default;
};

enum class SeedLimitAction : std::uint8_t { Pause, RemoveTorrent };
enum class CompletionModeOverride : std::uint8_t { Global, Seed, Pause };

struct SessionSettings {
    std::filesystem::path download_dir{"downloads"};
    std::filesystem::path state_dir{};
    std::uint16_t listen_port{51413};
    std::uint32_t max_connections_per_torrent{60};
    std::uint32_t max_global_connections{200};
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    std::size_t disk_cache_bytes{32ULL * 1024ULL * 1024ULL};
    EncryptionPolicy encryption{EncryptionPolicy::Prefer};
    TransportMode transport_mode{TransportMode::PreferUtp};
    ProxySettings proxy{};
    IpFilterSettings ip_filter{};
    bool enable_dht{true};
    bool enable_pex{true};
    bool enable_lsd{true};
    bool enable_port_mapping{true};
    double seed_ratio_limit{0.0};
    std::uint32_t seed_time_limit_minutes{0};
    bool pause_on_complete{false};
    SeedLimitAction seed_limit_action{SeedLimitAction::Pause};
    QueueSettings queue{};
    std::vector<CategoryConfig> categories;
    std::vector<std::string> tags;
    std::vector<std::string> banned_ips;
    std::vector<WatchFolderConfig> watch_folders;
    AltSpeedSettings alt_speed{};
    StorageStagingSettings storage_staging{};
    CompletionHookSettings completion{};
    ThemeMode theme_mode{ThemeMode::System};
    bool dark_theme{true};
    bool close_to_tray{false};
    bool clipboard_magnet_watcher{false};
    bool check_for_updates_on_startup{false};
    bool anonymous_mode{false};
    bool prevent_sleep_while_downloading{true};
    bool default_auto_tmm{true};
    std::string bind_interface;
};

[[nodiscard]] std::vector<std::byte> EncodeSettings(const SessionSettings& settings);
[[nodiscard]] Result<SessionSettings> DecodeSettings(std::span<const std::byte> data,
                                                     bool* secret_decrypt_failed = nullptr);

} // namespace harbour
