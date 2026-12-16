#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>

namespace harbour {

struct CrashNotice {
    std::filesystem::path dump_path;
    std::filesystem::path log_path;
};

/// Installs the Windows unhandled-exception minidump and crash log handler under
/// <state_dir>/crashes.
void InstallCrashHandler(const std::filesystem::path& state_dir,
                         std::string_view app_version) noexcept;

/// Updates the lock-free crash log tail snapshot written into companion .log files on crash.
void UpdateCrashLogSnapshot(std::string_view redacted_recent_logs) noexcept;

/// Restores previous unhandled-exception filters and disarms the crash handler.
void UninstallCrashHandler() noexcept;

/// Retains at most `keep_latest` newest crash pairs (.dmp and .log) inside `crashes_dir`.
void PruneCrashDirectory(const std::filesystem::path& crashes_dir,
                         std::size_t keep_latest = 5U) noexcept;

/// Reads and removes any pending crash marker created by a previous crashed run.
[[nodiscard]] std::optional<CrashNotice>
ConsumeNewCrashNotice(const std::filesystem::path& state_dir) noexcept;

} // namespace harbour
