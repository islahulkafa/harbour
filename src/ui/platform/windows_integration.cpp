#include "ui/platform/windows_integration.hpp"

#include "ui/layout/ipc_codec.hpp"

#include <cstring>
#include <shlobj.h>
#include <string_view>

namespace harbour {
namespace {

constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\HarbourBitTorrentSingleInstance";
constexpr wchar_t kPersonalizeSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kTorrentProgId[] = L"Harbour.Torrent";

[[nodiscard]] std::wstring CurrentExecutablePath() {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) {
        return {};
    }
    buf.resize(len);
    return buf;
}

[[nodiscard]] std::wstring ReadHkcuString(const wchar_t* subkey, const wchar_t* value_name) {
    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS q1 =
        RegGetValueW(HKEY_CURRENT_USER, subkey, value_name, RRF_RT_REG_SZ, &type, nullptr, &bytes);
    if (q1 != ERROR_SUCCESS || bytes < sizeof(wchar_t)) {
        return {};
    }
    std::wstring out(bytes / sizeof(wchar_t), L'\0');
    const LSTATUS q2 = RegGetValueW(HKEY_CURRENT_USER, subkey, value_name, RRF_RT_REG_SZ, &type,
                                    out.data(), &bytes);
    if (q2 != ERROR_SUCCESS) {
        return {};
    }
    while (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] bool WriteHkcuString(const wchar_t* subkey, const wchar_t* value_name,
                                   std::wstring_view value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1U) * sizeof(wchar_t));
    const std::wstring terminated(value);
    const LSTATUS st = RegSetValueExW(key, value_name, 0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(terminated.c_str()), bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

} // namespace

SingleInstanceGuard::~SingleInstanceGuard() noexcept {
    if (mutex_ != nullptr) {
        CloseHandle(mutex_);
        mutex_ = nullptr;
    }
}

std::wstring CurrentExecutableDir() {
    const auto path = CurrentExecutablePath();
    return path.substr(0, path.find_last_of(L"\\/") + 1);
}

namespace {
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring LoginCommand(bool portable, bool minimized) {
    const auto exe = CurrentExecutablePath();
    if (exe.empty()) {
        return {};
    }
    return L"\"" + exe + L"\"" + (portable ? L" --portable" : L"") +
           (minimized ? L" --minimized" : L"");
}
} // namespace

bool IsAutoStartEnabled(bool portable) noexcept {
    const auto value = ReadHkcuString(kRunKey, L"Harbour");
    return !value.empty() &&
           (value == LoginCommand(portable, false) || value == LoginCommand(portable, true));
}

bool SetAutoStartEnabled(bool enabled, bool minimized, bool portable) noexcept {
    if (!enabled) {
        return !IsAutoStartEnabled(portable) ||
               RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"Harbour") == ERROR_SUCCESS;
    }
    const auto command = LoginCommand(portable, minimized);
    return !command.empty() && command.size() <= 260 &&
           WriteHkcuString(kRunKey, L"Harbour", command);
}

bool SingleInstanceGuard::AcquireOrForward(std::span<const std::string> args,
                                           const std::wstring& instance_key) noexcept {
    const auto name = kSingleInstanceMutexName + instance_key;
    mutex_ = CreateMutexW(nullptr, FALSE, name.c_str());
    if (mutex_ == nullptr) {
        return true;
    }
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        return true;
    }

    const auto tag = L"Harbour.Instance" + instance_key;
    HWND target = nullptr;
    for (int attempt = 0; attempt < 40; ++attempt) {
        while ((target = FindWindowExW(nullptr, target, kHarbourWindowClassName, nullptr))) {
            if (GetPropW(target, tag.c_str())) {
                break;
            }
        }
        if (target != nullptr) {
            break;
        }
        Sleep(50);
    }
    if (target != nullptr) {
        DWORD target_pid = 0;
        GetWindowThreadProcessId(target, &target_pid);
        if (target_pid != 0) {
            AllowSetForegroundWindow(target_pid);
        }
        const std::string payload = EncodeIpcArgs(args);
        COPYDATASTRUCT cds{};
        cds.dwData = kHarbourIpcCopyDataMagic;
        cds.cbData = static_cast<DWORD>(payload.size());
        cds.lpData = payload.empty() ? nullptr : const_cast<char*>(payload.data());
        DWORD_PTR result = 0;
        SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                            SMTO_ABORTIFHUNG, 2000, &result);
    }

    CloseHandle(mutex_);
    mutex_ = nullptr;
    return false;
}

bool SystemPrefersDarkTheme() noexcept {
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    const LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, kPersonalizeSubkey, L"AppsUseLightTheme",
                                    RRF_RT_REG_DWORD, nullptr, &value, &bytes);
    if (st != ERROR_SUCCESS) {
        return true;
    }
    return value == 0;
}

bool AreShellAssociationsRegistered() noexcept {
    const std::wstring exe = CurrentExecutablePath();
    if (exe.empty()) {
        return false;
    }
    const std::wstring expected_cmd = L"\"" + exe + L"\" \"%1\"";
    const std::wstring torrent_prog = ReadHkcuString(L"Software\\Classes\\.torrent", nullptr);
    const std::wstring torrent_cmd =
        ReadHkcuString(L"Software\\Classes\\Harbour.Torrent\\shell\\open\\command", nullptr);
    const std::wstring magnet_cmd =
        ReadHkcuString(L"Software\\Classes\\magnet\\shell\\open\\command", nullptr);
    return torrent_prog == kTorrentProgId && torrent_cmd == expected_cmd &&
           magnet_cmd == expected_cmd;
}

bool RegisterShellAssociations() noexcept {
    const std::wstring exe = CurrentExecutablePath();
    if (exe.empty()) {
        return false;
    }
    const std::wstring cmd = L"\"" + exe + L"\" \"%1\"";

    bool ok = true;
    ok &= WriteHkcuString(L"Software\\Classes\\.torrent", nullptr, kTorrentProgId);
    ok &= WriteHkcuString(L"Software\\Classes\\Harbour.Torrent", nullptr, L"BitTorrent File");
    ok &= WriteHkcuString(L"Software\\Classes\\Harbour.Torrent\\DefaultIcon", nullptr,
                          L"\"" + exe + L"\",0");
    ok &=
        WriteHkcuString(L"Software\\Classes\\Harbour.Torrent\\shell\\open\\command", nullptr, cmd);
    ok &= WriteHkcuString(L"Software\\Classes\\magnet", nullptr, L"URL:Magnet URI");
    ok &= WriteHkcuString(L"Software\\Classes\\magnet", L"URL Protocol", L"");
    ok &= WriteHkcuString(L"Software\\Classes\\magnet\\shell\\open\\command", nullptr, cmd);

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

bool UnregisterShellAssociations() noexcept {
    const std::wstring exe = CurrentExecutablePath();
    const std::wstring expected_cmd = exe.empty() ? std::wstring{} : (L"\"" + exe + L"\" \"%1\"");

    if (ReadHkcuString(L"Software\\Classes\\.torrent", nullptr) == kTorrentProgId) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Classes\\.torrent", nullptr);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Harbour.Torrent");

    if (!expected_cmd.empty() && ReadHkcuString(L"Software\\Classes\\magnet\\shell\\open\\command",
                                                nullptr) == expected_cmd) {
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\magnet");
    }

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

void SetSystemSleepInhibited(bool inhibit) noexcept {
    const EXECUTION_STATE flags = inhibit ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS;
    (void)SetThreadExecutionState(flags);
}

bool ExecuteSystemPowerAction(SystemPowerAction action) noexcept {
    if (action == SystemPowerAction::Sleep || action == SystemPowerAction::Hibernate) {
        HMODULE mod = LoadLibraryW(L"PowrProf.dll");
        if (mod == nullptr) {
            return false;
        }
        FARPROC proc = GetProcAddress(mod, "SetSuspendState");
        if (proc == nullptr) {
            FreeLibrary(mod);
            return false;
        }
        using SetSuspendStateFn = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
        SetSuspendStateFn fn = nullptr;
        std::memcpy(&fn, &proc, sizeof(fn));
        const BOOLEAN hibernate = (action == SystemPowerAction::Hibernate) ? TRUE : FALSE;
        const BOOLEAN ok = fn(hibernate, FALSE, FALSE);
        FreeLibrary(mod);
        return ok != FALSE;
    }

    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        TOKEN_PRIVILEGES tp{};
        if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
        }
        CloseHandle(token);
    }
    return InitiateSystemShutdownExW(nullptr, nullptr, 0, TRUE, FALSE, 0x00040000U) != FALSE;
}

} // namespace harbour
