#pragma once

#include <cstdint>
#include <span>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

inline constexpr ULONG_PTR kHarbourIpcCopyDataMagic = 0x48415242ULL;
inline constexpr wchar_t kHarbourWindowClassName[] = L"HarbourMainWindowClass";

class SingleInstanceGuard {
public:
    SingleInstanceGuard() = default;
    ~SingleInstanceGuard() noexcept;

    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard(SingleInstanceGuard&&) = delete;
    SingleInstanceGuard& operator=(SingleInstanceGuard&&) = delete;

    [[nodiscard]] bool AcquireOrForward(std::span<const std::string> args,
                                        const std::wstring& instance_key = {}) noexcept;

private:
    HANDLE mutex_{nullptr};
};

[[nodiscard]] std::wstring CurrentExecutableDir();
[[nodiscard]] bool IsAutoStartEnabled(bool portable) noexcept;
[[nodiscard]] bool SetAutoStartEnabled(bool enabled, bool minimized, bool portable) noexcept;

[[nodiscard]] bool SystemPrefersDarkTheme() noexcept;
[[nodiscard]] bool AreShellAssociationsRegistered() noexcept;
[[nodiscard]] bool RegisterShellAssociations() noexcept;
[[nodiscard]] bool UnregisterShellAssociations() noexcept;

enum class SystemPowerAction : std::uint8_t { Sleep = 0, Hibernate = 1, Shutdown = 2 };

void SetSystemSleepInhibited(bool inhibit) noexcept;
[[nodiscard]] bool ExecuteSystemPowerAction(SystemPowerAction action) noexcept;

} // namespace harbour
