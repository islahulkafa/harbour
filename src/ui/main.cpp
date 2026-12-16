#include "ui/app.hpp"
#include "ui/platform/windows_integration.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#include <string>
#include <vector>

namespace {

[[nodiscard]] std::vector<std::string> ParseCommandLineArgs() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    if (argv == nullptr) {
        return args;
    }
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view w(argv[i]);
        const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                               nullptr, 0, nullptr, nullptr);
        if (needed > 0) {
            std::string s(static_cast<std::size_t>(needed), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), needed,
                                nullptr, nullptr);
            args.push_back(std::move(s));
        }
    }
    LocalFree(static_cast<HLOCAL>(argv));
    return args;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const auto launch = harbour::HarbourApp::LaunchConfig(ParseCommandLineArgs());
    harbour::SingleInstanceGuard instance_guard;
    if (!instance_guard.AcquireOrForward(launch.args, launch.instance_key)) {
        return 0;
    }

    harbour::HarbourApp app;
    if (!app.Initialize(launch)) {
        return 1;
    }
    return app.Run();
}
