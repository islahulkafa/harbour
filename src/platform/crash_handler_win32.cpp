#include "platform/crash_handler.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dbghelp.h>
#endif

namespace harbour {

namespace {

#ifdef _WIN32
inline constexpr std::size_t kCrashLogBufferBytes = 16384U;

struct CrashHandlerState {
    std::atomic<bool> installed{false};
    std::atomic<bool> handling_crash{false};
    LPTOP_LEVEL_EXCEPTION_FILTER prev_filter{nullptr};
    std::array<wchar_t, 1024> crashes_dir{};
    std::array<char, 64> app_version{};

    std::mutex log_write_mutex;
    std::array<std::array<char, kCrashLogBufferBytes>, 2> log_bufs{};
    std::array<std::size_t, 2> log_lens{};
    std::atomic<std::size_t> active_log_idx{0U};
};

CrashHandlerState& State() noexcept {
    static CrashHandlerState s;
    return s;
}

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);

void AppendAscii(std::span<char> dst, std::size_t& pos, std::string_view text) noexcept {
    if (pos >= dst.size()) {
        return;
    }
    const std::size_t avail = dst.size() - pos;
    const std::size_t n = std::min(avail, text.size());
    if (n > 0U) {
        std::memcpy(dst.subspan(pos).data(), text.data(), n);
        pos += n;
    }
}

void AppendUint(std::span<char> dst, std::size_t& pos, std::uint64_t val,
                std::size_t min_digits = 1U) noexcept {
    std::array<char, 32> tmp{};
    std::size_t n = 0U;
    if (val == 0ULL) {
        tmp[n++] = '0';
    } else {
        while (val > 0ULL && n < tmp.size()) {
            tmp[n++] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    while (n < min_digits && n < tmp.size()) {
        tmp[n++] = '0';
    }
    while (n > 0U && pos < dst.size()) {
        dst[pos++] = tmp[--n];
    }
}

void AppendHex(std::span<char> dst, std::size_t& pos, std::uint64_t val) noexcept {
    static constexpr std::array<char, 16> kHex{'0', '1', '2', '3', '4', '5', '6', '7',
                                               '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    AppendAscii(dst, pos, "0x");
    std::array<char, 16> tmp{};
    std::size_t n = 0U;
    if (val == 0ULL) {
        tmp[n++] = '0';
    } else {
        while (val > 0ULL && n < tmp.size()) {
            tmp[n++] = kHex.at(static_cast<std::size_t>(val & 0x0FULL));
            val >>= 4ULL;
        }
    }
    while (n > 0U && pos < dst.size()) {
        dst[pos++] = tmp[--n];
    }
}

void WriteRawUtf8(HANDLE h, std::string_view text) noexcept {
    if (h == INVALID_HANDLE_VALUE || text.empty()) {
        return;
    }
    DWORD written = 0;
    (void)WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

void BuildCrashPaths(const wchar_t* dir, const SYSTEMTIME& st, DWORD pid,
                     std::span<wchar_t> dmp_path, std::span<wchar_t> log_path,
                     std::span<wchar_t> marker_path) noexcept {
    std::array<wchar_t, 128> stem{};
    swprintf_s(stem.data(), stem.size(), L"harbour-%04u%02u%02u-%02u%02u%02u-pid%lu",
               static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
               static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
               static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
               static_cast<unsigned long>(pid));
    swprintf_s(dmp_path.data(), dmp_path.size(), L"%ls\\%ls.dmp", dir, stem.data());
    swprintf_s(log_path.data(), log_path.size(), L"%ls\\%ls.log", dir, stem.data());
    swprintf_s(marker_path.data(), marker_path.size(), L"%ls\\last_crash.marker", dir);
}

void WideToUtf8Fixed(const wchar_t* wide, std::span<char> out) noexcept {
    if (out.empty()) {
        return;
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(),
                                      static_cast<int>(out.size()), nullptr, nullptr);
    if (n <= 0) {
        out[0] = '\0';
    }
}

LONG WINAPI HarbourUnhandledExceptionFilter(EXCEPTION_POINTERS* exc) noexcept {
    CrashHandlerState& s = State();
    if (!s.installed.load(std::memory_order_acquire) || s.handling_crash.exchange(true)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    const DWORD pid = GetCurrentProcessId();
    const DWORD tid = GetCurrentThreadId();

    std::array<wchar_t, 1200> dmp_path{};
    std::array<wchar_t, 1200> log_path{};
    std::array<wchar_t, 1200> marker_path{};
    BuildCrashPaths(s.crashes_dir.data(), st, pid, dmp_path, log_path, marker_path);

    bool dump_ok = false;
    if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll"); dbghelp != nullptr) {
        const auto write_dump =
            reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
        if (write_dump != nullptr) {
            HANDLE hdmp = CreateFileW(dmp_path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hdmp != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = tid;
                mei.ExceptionPointers = exc;
                mei.ClientPointers = FALSE;
                const auto dump_type = static_cast<MINIDUMP_TYPE>(
                    static_cast<unsigned>(MiniDumpWithIndirectlyReferencedMemory) |
                    static_cast<unsigned>(MiniDumpWithThreadInfo) |
                    static_cast<unsigned>(MiniDumpWithUnloadedModules));
                dump_ok = write_dump(GetCurrentProcess(), pid, hdmp, dump_type,
                                     exc != nullptr ? &mei : nullptr, nullptr, nullptr) != FALSE;
                CloseHandle(hdmp);
            }
        }
        FreeLibrary(dbghelp);
    }

    HANDLE hlog = CreateFileW(log_path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hlog != INVALID_HANDLE_VALUE) {
        std::array<char, 1024> hdr{};
        std::size_t pos = 0U;
        AppendAscii(hdr, pos, "Harbour Crash Report\r\nVersion: ");
        AppendAscii(hdr, pos, std::string_view(s.app_version.data()));
        AppendAscii(hdr, pos, "\r\nTimestamp: ");
        AppendUint(hdr, pos, st.wYear, 4U);
        AppendAscii(hdr, pos, "-");
        AppendUint(hdr, pos, st.wMonth, 2U);
        AppendAscii(hdr, pos, "-");
        AppendUint(hdr, pos, st.wDay, 2U);
        AppendAscii(hdr, pos, " ");
        AppendUint(hdr, pos, st.wHour, 2U);
        AppendAscii(hdr, pos, ":");
        AppendUint(hdr, pos, st.wMinute, 2U);
        AppendAscii(hdr, pos, ":");
        AppendUint(hdr, pos, st.wSecond, 2U);
        AppendAscii(hdr, pos, "\r\nPID: ");
        AppendUint(hdr, pos, pid);
        AppendAscii(hdr, pos, "  TID: ");
        AppendUint(hdr, pos, tid);
        AppendAscii(hdr, pos, "\r\nMinidump written: ");
        AppendAscii(hdr, pos, dump_ok ? "yes" : "no");
        if (exc != nullptr && exc->ExceptionRecord != nullptr) {
            AppendAscii(hdr, pos, "\r\nException Code: ");
            AppendHex(hdr, pos, exc->ExceptionRecord->ExceptionCode);
            AppendAscii(hdr, pos, "\r\nException Address: ");
            AppendHex(hdr, pos,
                      reinterpret_cast<std::uintptr_t>(exc->ExceptionRecord->ExceptionAddress));
        }
        AppendAscii(hdr, pos, "\r\n\r\n--- Recent Redacted Session Logs ---\r\n");
        WriteRawUtf8(hlog, std::string_view(hdr.data(), pos));

        const std::size_t log_idx = s.active_log_idx.load(std::memory_order_acquire) & 1U;
        const std::size_t log_len = std::min(s.log_lens.at(log_idx), kCrashLogBufferBytes);
        WriteRawUtf8(hlog, std::string_view(s.log_bufs.at(log_idx).data(), log_len));
        CloseHandle(hlog);
    }

    HANDLE hmark = CreateFileW(marker_path.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hmark != INVALID_HANDLE_VALUE) {
        std::array<char, 2048> utf8_dmp{};
        std::array<char, 2048> utf8_log{};
        WideToUtf8Fixed(dmp_path.data(), utf8_dmp);
        WideToUtf8Fixed(log_path.data(), utf8_log);
        WriteRawUtf8(hmark, std::string_view(utf8_dmp.data()));
        WriteRawUtf8(hmark, "\n");
        WriteRawUtf8(hmark, std::string_view(utf8_log.data()));
        WriteRawUtf8(hmark, "\n");
        CloseHandle(hmark);
    }

    return s.prev_filter != nullptr ? s.prev_filter(exc) : EXCEPTION_CONTINUE_SEARCH;
}
#endif

} // namespace

void InstallCrashHandler(const std::filesystem::path& state_dir,
                         std::string_view app_version) noexcept {
#ifdef _WIN32
    try {
        if (state_dir.empty()) {
            return;
        }
        const std::filesystem::path crashes_dir = state_dir / "crashes";
        std::error_code ec;
        std::filesystem::create_directories(crashes_dir, ec);
        if (ec) {
            return;
        }

        CrashHandlerState& s = State();
        const std::wstring wdir = crashes_dir.wstring();
        if (wdir.size() >= s.crashes_dir.size()) {
            return;
        }
        std::ranges::fill(s.crashes_dir, L'\0');
        std::memcpy(s.crashes_dir.data(), wdir.data(), wdir.size() * sizeof(wchar_t));

        std::ranges::fill(s.app_version, '\0');
        const std::size_t ver_n = std::min(app_version.size(), s.app_version.size() - 1U);
        if (ver_n > 0U) {
            std::memcpy(s.app_version.data(), app_version.data(), ver_n);
        }

        if (!s.installed.exchange(true, std::memory_order_acq_rel)) {
            s.handling_crash.store(false, std::memory_order_release);
            s.prev_filter = SetUnhandledExceptionFilter(HarbourUnhandledExceptionFilter);
        }
    } catch (...) {
    }
#else
    (void)state_dir;
    (void)app_version;
#endif
}

void UpdateCrashLogSnapshot(std::string_view redacted_recent_logs) noexcept {
#ifdef _WIN32
    CrashHandlerState& s = State();
    std::scoped_lock lock(s.log_write_mutex);
    const std::size_t next_idx = 1U - (s.active_log_idx.load(std::memory_order_relaxed) & 1U);
    const std::size_t n = std::min(redacted_recent_logs.size(), kCrashLogBufferBytes);
    if (n > 0U) {
        std::memcpy(s.log_bufs.at(next_idx).data(), redacted_recent_logs.data(), n);
    }
    s.log_lens.at(next_idx) = n;
    s.active_log_idx.store(next_idx, std::memory_order_release);
#else
    (void)redacted_recent_logs;
#endif
}

void UninstallCrashHandler() noexcept {
#ifdef _WIN32
    CrashHandlerState& s = State();
    if (s.installed.exchange(false, std::memory_order_acq_rel)) {
        SetUnhandledExceptionFilter(s.prev_filter);
        s.prev_filter = nullptr;
    }
#endif
}

void PruneCrashDirectory(const std::filesystem::path& crashes_dir,
                         std::size_t keep_latest) noexcept {
    try {
        std::error_code ec;
        if (!std::filesystem::is_directory(crashes_dir, ec)) {
            return;
        }
        std::vector<std::filesystem::path> dumps;
        for (const auto& entry : std::filesystem::directory_iterator(crashes_dir, ec)) {
            if (ec) {
                break;
            }
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const auto& p = entry.path();
            if (p.extension() == ".dmp" && p.filename().string().starts_with("harbour-")) {
                dumps.push_back(p);
            }
        }
        std::ranges::sort(dumps,
                          [](const std::filesystem::path& a, const std::filesystem::path& b) {
                              return a.filename().string() > b.filename().string();
                          });
        for (std::size_t i = keep_latest; i < dumps.size(); ++i) {
            std::filesystem::remove(dumps[i], ec);
            std::filesystem::path companion = dumps[i];
            companion.replace_extension(".log");
            std::filesystem::remove(companion, ec);
        }
    } catch (...) {
    }
}

std::optional<CrashNotice> ConsumeNewCrashNotice(const std::filesystem::path& state_dir) noexcept {
    try {
        if (state_dir.empty()) {
            return std::nullopt;
        }
        const std::filesystem::path marker = state_dir / "crashes" / "last_crash.marker";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(marker, ec)) {
            return std::nullopt;
        }
        CrashNotice notice;
        {
            std::ifstream in(marker);
            std::string line1;
            std::string line2;
            if (std::getline(in, line1) && !line1.empty()) {
                notice.dump_path = std::filesystem::path(line1);
            }
            if (std::getline(in, line2) && !line2.empty()) {
                notice.log_path = std::filesystem::path(line2);
            }
        }
        std::filesystem::remove(marker, ec);
        if (notice.dump_path.empty() && notice.log_path.empty()) {
            return std::nullopt;
        }
        return notice;
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace harbour
