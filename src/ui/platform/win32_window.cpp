#include "ui/platform/win32_window.hpp"

#include "ui/layout/ipc_codec.hpp"
#include "ui/platform/com_ptr.hpp"
#include "ui/platform/windows_integration.hpp"

#include <algorithm>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>

namespace harbour {
namespace {

constexpr wchar_t kWindowClassName[] = L"HarbourMainWindowClass";
constexpr UINT kWmAppWake = WM_APP + 1;
constexpr UINT kWmTrayCallback = WM_APP + 2;
constexpr UINT kTrayIconId = 1;
constexpr UINT_PTR kHoverTimerId = 1;
constexpr UINT_PTR kCursorTimerId = 2;
constexpr UINT_PTR kAnimTimerId = 3;
constexpr DWORD kDwmUseImmersiveDarkMode = 20;

[[nodiscard]] float ExtractX(LPARAM lparam) noexcept {
    return static_cast<float>(static_cast<std::int16_t>(LOWORD(lparam)));
}

[[nodiscard]] float ExtractY(LPARAM lparam) noexcept {
    return static_cast<float>(static_cast<std::int16_t>(HIWORD(lparam)));
}

[[nodiscard]] bool IsKeyDown(int vk) noexcept { return (GetKeyState(vk) & 0x8000) != 0; }

[[nodiscard]] std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed,
                        nullptr, nullptr);
    return out;
}

[[nodiscard]] std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

[[nodiscard]] bool PointInQuad(float px, float py, float x0, float y0, float x1, float y1, float x2,
                               float y2, float x3, float y3) noexcept {
    auto cross = [](float ax, float ay, float bx, float by, float cx, float cy) noexcept {
        return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    };
    const float c0 = cross(x0, y0, x1, y1, px, py);
    const float c1 = cross(x1, y1, x2, y2, px, py);
    const float c2 = cross(x2, y2, x3, y3, px, py);
    const float c3 = cross(x3, y3, x0, y0, px, py);
    return (c0 >= 0.0F && c1 >= 0.0F && c2 >= 0.0F && c3 >= 0.0F) ||
           (c0 <= 0.0F && c1 <= 0.0F && c2 <= 0.0F && c3 <= 0.0F);
}

[[nodiscard]] HICON CreateHarbourHicon(int size) noexcept {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS,
                                         &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (color_bmp == nullptr || bits == nullptr) {
        return nullptr;
    }

    auto* pixels = static_cast<std::uint32_t*>(bits);
    const float fsz = static_cast<float>(size);

    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            std::uint32_t sum_a = 0;
            std::uint32_t sum_r = 0;
            std::uint32_t sum_g = 0;
            std::uint32_t sum_b = 0;
            for (int sy = 0; sy < 4; ++sy) {
                for (int sx = 0; sx < 4; ++sx) {
                    const float x =
                        static_cast<float>(px) + (static_cast<float>(sx) + 0.5F) * 0.25F;
                    const float y =
                        static_cast<float>(py) + (static_cast<float>(sy) + 0.5F) * 0.25F;
                    const float gx = (x / fsz) * 24.0F;
                    const float gy = (y / fsz) * 24.0F;

                    const bool in_left =
                        (gx >= 2.0F && gx <= 7.0F && gy >= 2.0F && gy <= 19.0F) ||
                        (gx >= 7.0F && gx <= 11.0F && gy >= 6.0F && gy <= 11.0F) ||
                        (gx >= 11.0F && gx <= 14.0F && gy >= 6.0F && gy <= 11.0F &&
                         PointInQuad(gx, gy, 11.0F, 6.0F, 14.0F, 6.0F, 14.0F, 8.0F, 11.0F, 11.0F));
                    const bool in_right =
                        (gx >= 17.0F && gx <= 22.0F && gy >= 5.0F && gy <= 22.0F) ||
                        (gx >= 13.0F && gx <= 17.0F && gy >= 13.0F && gy <= 18.0F) ||
                        (gx >= 10.0F && gx <= 13.0F && gy >= 13.0F && gy <= 18.0F &&
                         PointInQuad(gx, gy, 10.0F, 16.0F, 13.0F, 13.0F, 13.0F, 18.0F, 10.0F,
                                     18.0F));

                    if (in_left) {
                        sum_a += 255U;
                        sum_r += 0x1BU;
                        sum_g += 0x5EU;
                        sum_b += 0x8AU;
                    } else if (in_right) {
                        sum_a += 255U;
                        sum_r += 0x32U;
                        sum_g += 0x8CU;
                        sum_b += 0xC1U;
                    }
                }
            }
            const std::uint32_t a = sum_a / 16U;
            const std::uint32_t r = sum_r / 16U;
            const std::uint32_t g = sum_g / 16U;
            const std::uint32_t b = sum_b / 16U;
            pixels[py * size + px] = (a << 24U) | (r << 16U) | (g << 8U) | b;
        }
    }

    HBITMAP mask_bmp = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask_bmp;
    ii.hbmColor = color_bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color_bmp);
    if (mask_bmp != nullptr) {
        DeleteObject(mask_bmp);
    }
    return icon;
}

} // namespace

Win32Window::~Win32Window() noexcept { Destroy(); }

bool Win32Window::Create(const std::wstring& title, int width, int height, Win32Callbacks callbacks,
                         Win32WindowOptions options) {
    callbacks_ = std::move(callbacks);
    is_main_window_ = options.is_main_window;

    if (is_main_window_) {
        const HRESULT com_hr =
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(com_hr)) {
            com_initialized_ = true;
        }

        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = &Win32Window::WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    static HICON app_icon_lg = CreateHarbourHicon(GetSystemMetrics(SM_CXICON));
    static HICON app_icon_sm = CreateHarbourHicon(GetSystemMetrics(SM_CXSMICON));
    wc.hIcon = app_icon_lg != nullptr ? app_icon_lg : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = app_icon_sm != nullptr ? app_icon_sm : LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    UINT sys_dpi = GetDpiForSystem();
    if (options.owner != nullptr) {
        sys_dpi = GetDpiForWindow(options.owner);
    }
    dpi_scale_ = static_cast<float>(sys_dpi) / 96.0F;
    const int phys_w = static_cast<int>(static_cast<float>(width) * dpi_scale_);
    const int phys_h = static_cast<int>(static_cast<float>(height) * dpi_scale_);

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!options.resizable) {
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }

    RECT rect{0, 0, phys_w, phys_h};
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, sys_dpi);
    const int win_w = rect.right - rect.left;
    const int win_h = rect.bottom - rect.top;

    int pos_x = CW_USEDEFAULT;
    int pos_y = CW_USEDEFAULT;
    if (options.owner != nullptr) {
        RECT owner_rect{};
        if (GetWindowRect(options.owner, &owner_rect)) {
            pos_x = owner_rect.left + ((owner_rect.right - owner_rect.left) - win_w) / 2;
            pos_y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) - win_h) / 2;
        }
    }

    hwnd_ = CreateWindowExW(0, kWindowClassName, title.c_str(), style, pos_x, pos_y, win_w, win_h,
                            nullptr, nullptr, instance, this);
    if (hwnd_ == nullptr) {
        return false;
    }

    const UINT win_dpi = GetDpiForWindow(hwnd_);
    dpi_scale_ = static_cast<float>(win_dpi) / 96.0F;

    RECT client_rect{};
    GetClientRect(hwnd_, &client_rect);
    client_width_ = std::max(1L, client_rect.right - client_rect.left);
    client_height_ = std::max(1L, client_rect.bottom - client_rect.top);

    if (is_main_window_) {
        DragAcceptFiles(hwnd_, TRUE);
        AddTrayIcon();
    }
    SetDarkTitleBar(true);

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

void Win32Window::Destroy() noexcept {
    RemoveTrayIcon();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (com_initialized_) {
        CoUninitialize();
        com_initialized_ = false;
    }
}

int Win32Window::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void Win32Window::RequestRedraw() noexcept {
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void Win32Window::PostWake() noexcept {
    if (hwnd_ == nullptr) {
        return;
    }
    if (!wake_pending_.exchange(true, std::memory_order_acq_rel)) {
        PostMessageW(hwnd_, kWmAppWake, 0, 0);
    }
}

void Win32Window::ScheduleHoverTimer(std::uint32_t delay_ms) noexcept {
    if (hwnd_ != nullptr) {
        SetTimer(hwnd_, kHoverTimerId, delay_ms, nullptr);
    }
}

void Win32Window::CancelHoverTimer() noexcept {
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kHoverTimerId);
    }
}

void Win32Window::ResetCursorTimer(std::uint32_t interval_ms) noexcept {
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kCursorTimerId);
        SetTimer(hwnd_, kCursorTimerId, interval_ms, nullptr);
    }
}

void Win32Window::SetAnimationActive(bool active) noexcept {
    if (hwnd_ == nullptr || active == anim_timer_active_) {
        return;
    }
    anim_timer_active_ = active;
    if (active) {
        SetTimer(hwnd_, kAnimTimerId, 8, nullptr);
    } else {
        KillTimer(hwnd_, kAnimTimerId);
    }
}

bool Win32Window::SystemAnimationsEnabled() noexcept {
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) != FALSE) {
        return enabled != FALSE;
    }
    return true;
}

void Win32Window::SetDarkTitleBar(bool dark) noexcept {
    if (hwnd_ == nullptr) {
        return;
    }
    const BOOL value = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &value, sizeof(value));
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void Win32Window::SetWindowTitle(const std::wstring& title) noexcept {
    if (hwnd_ != nullptr) {
        SetWindowTextW(hwnd_, title.c_str());
    }
}

static const wchar_t* CursorResourceFor(CursorShape shape) noexcept {
    switch (shape) {
    case CursorShape::Hand:
        return IDC_HAND;
    case CursorShape::IBeam:
        return IDC_IBEAM;
    case CursorShape::SizeWE:
        return IDC_SIZEWE;
    case CursorShape::SizeNS:
        return IDC_SIZENS;
    case CursorShape::Arrow:
    default:
        return IDC_ARROW;
    }
}

void Win32Window::SetCursorShape(CursorShape shape) noexcept {
    if (cursor_shape_ == shape) {
        return;
    }
    cursor_shape_ = shape;
    if (hwnd_ != nullptr) {
        SetCursor(LoadCursorW(nullptr, CursorResourceFor(shape)));
    }
}

WindowPlacementState Win32Window::GetPlacementState() const noexcept {
    WindowPlacementState out;
    if (hwnd_ == nullptr) {
        return has_last_placement_ ? last_placement_ : out;
    }
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd_, &wp)) {
        return has_last_placement_ ? last_placement_ : out;
    }
    out.x = wp.rcNormalPosition.left;
    out.y = wp.rcNormalPosition.top;
    out.width = std::max(640L, wp.rcNormalPosition.right - wp.rcNormalPosition.left);
    out.height = std::max(420L, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
    out.maximized = (wp.showCmd == SW_SHOWMAXIMIZED) ||
                    (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED) != 0);
    last_placement_ = out;
    has_last_placement_ = true;
    return out;
}

void Win32Window::RestorePlacementState(const WindowPlacementState& state) noexcept {
    if (hwnd_ == nullptr) {
        return;
    }
    RECT target{state.x, state.y, state.x + std::max(640, state.width),
                state.y + std::max(420, state.height)};
    HMONITOR mon = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        const LONG work_w = std::max(640L, mi.rcWork.right - mi.rcWork.left);
        const LONG work_h = std::max(420L, mi.rcWork.bottom - mi.rcWork.top);
        const LONG w = std::min(target.right - target.left, work_w);
        const LONG h = std::min(target.bottom - target.top, work_h);
        const LONG x = std::clamp(target.left, mi.rcWork.left, mi.rcWork.right - w);
        const LONG y = std::clamp(target.top, mi.rcWork.top, mi.rcWork.bottom - h);
        target = RECT{x, y, x + w, y + h};
    }
    SetWindowPos(hwnd_, nullptr, target.left, target.top, target.right - target.left,
                 target.bottom - target.top, SWP_NOZORDER | SWP_NOACTIVATE);
    if (state.maximized) {
        ShowWindow(hwnd_, SW_SHOWMAXIMIZED);
    }
}

void Win32Window::MinimizeToTray() noexcept {
    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_HIDE);
        minimized_ = true;
    }
}

void Win32Window::ShowAndRestore() noexcept {
    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_SHOW);
        if (IsIconic(hwnd_)) {
            ShowWindow(hwnd_, SW_RESTORE);
        }
        BringWindowToTop(hwnd_);
        SetForegroundWindow(hwnd_);
        minimized_ = false;
        RequestRedraw();
    }
}

void Win32Window::ShowTrayBalloon(const std::wstring& title, const std::wstring& message) noexcept {
    if (!tray_added_ || hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, message.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void Win32Window::RequestQuit() noexcept {
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

std::optional<std::filesystem::path> Win32Window::OpenTorrentFileDialog(HWND owner) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                dialog.PutVoid()))) {
        return std::nullopt;
    }
    const COMDLG_FILTERSPEC filters[] = {
        {L"BitTorrent Files (*.torrent)", L"*.torrent"},
        {L"All Files (*.*)", L"*.*"},
    };
    dialog->SetFileTypes(2, filters);
    dialog->SetTitle(L"Open Torrent File");
    if (FAILED(dialog->Show(owner))) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.Put()))) {
        return std::nullopt;
    }
    PWSTR raw_path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr) {
        return std::nullopt;
    }
    std::filesystem::path result(raw_path);
    CoTaskMemFree(raw_path);
    return result;
}

std::optional<std::filesystem::path> Win32Window::SaveFileDialog(HWND owner, const wchar_t* title,
                                                                 const wchar_t* filter_name,
                                                                 const wchar_t* filter_spec,
                                                                 const wchar_t* default_ext,
                                                                 const std::wstring& default_name) {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_IFileSaveDialog,
                                dialog.PutVoid()))) {
        return std::nullopt;
    }
    if (title != nullptr) {
        dialog->SetTitle(title);
    }
    if (filter_name != nullptr && filter_spec != nullptr) {
        const COMDLG_FILTERSPEC spec[] = {{filter_name, filter_spec}};
        dialog->SetFileTypes(1, spec);
    }
    if (default_ext != nullptr) {
        dialog->SetDefaultExtension(default_ext);
    }
    if (!default_name.empty()) {
        dialog->SetFileName(default_name.c_str());
    }
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    }
    if (FAILED(dialog->Show(owner))) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.Put()))) {
        return std::nullopt;
    }
    PWSTR raw_path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr) {
        return std::nullopt;
    }
    std::filesystem::path result(raw_path);
    CoTaskMemFree(raw_path);
    return result;
}

std::optional<std::filesystem::path>
Win32Window::SaveTorrentFileDialog(HWND owner, const std::wstring& default_name) {
    return SaveFileDialog(owner, L"Save Torrent File", L"Torrent Files (*.torrent)", L"*.torrent",
                          L"torrent", default_name);
}

std::optional<std::filesystem::path> Win32Window::BrowseFolderDialog(HWND owner) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                dialog.PutVoid()))) {
        return std::nullopt;
    }
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST);
    }
    dialog->SetTitle(L"Select Download Folder");
    if (FAILED(dialog->Show(owner))) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.Put()))) {
        return std::nullopt;
    }
    PWSTR raw_path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr) {
        return std::nullopt;
    }
    std::filesystem::path result(raw_path);
    CoTaskMemFree(raw_path);
    return result;
}

std::optional<std::filesystem::path> Win32Window::BrowseFileDialog(HWND owner, const wchar_t* title,
                                                                   const wchar_t* filter_name,
                                                                   const wchar_t* filter_spec) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                dialog.PutVoid()))) {
        return std::nullopt;
    }
    const COMDLG_FILTERSPEC spec[] = {{filter_name, filter_spec}, {L"All Files", L"*.*"}};
    dialog->SetFileTypes(2, spec);
    dialog->SetTitle(title);
    if (FAILED(dialog->Show(owner))) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.Put()))) {
        return std::nullopt;
    }
    PWSTR raw_path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || raw_path == nullptr) {
        return std::nullopt;
    }
    std::filesystem::path result(raw_path);
    CoTaskMemFree(raw_path);
    return result;
}

std::string Win32Window::GetClipboardText(HWND owner) {
    if (!OpenClipboard(owner)) {
        return {};
    }
    std::string out;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT); data != nullptr) {
        if (const auto* wstr = static_cast<const wchar_t*>(GlobalLock(data)); wstr != nullptr) {
            out = WideToUtf8(wstr);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return out;
}

void Win32Window::SetClipboardText(HWND owner, std::string_view utf8) {
    if (!OpenClipboard(owner)) {
        return;
    }
    EmptyClipboard();
    const std::wstring wide = Utf8ToWide(utf8);
    const std::size_t bytes = (wide.size() + 1U) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem != nullptr) {
        void* dst = GlobalLock(mem);
        if (dst != nullptr) {
            std::memcpy(dst, wide.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

LRESULT CALLBACK Win32Window::WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        auto* self = static_cast<Win32Window*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    auto* self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return self->HandleMessage(hwnd, msg, wparam, lparam);
}

LRESULT Win32Window::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
    case WM_SIZE: {
        client_width_ = static_cast<int>(LOWORD(lparam));
        client_height_ = static_cast<int>(HIWORD(lparam));
        minimized_ = (wparam == SIZE_MINIMIZED) || client_width_ == 0 || client_height_ == 0;
        if (is_main_window_) {
            (void)GetPlacementState();
        }
        if (callbacks_.on_resize) {
            callbacks_.on_resize(client_width_, client_height_, minimized_);
        }
        return 0;
    }
    case WM_EXITSIZEMOVE: {
        if (is_main_window_) {
            (void)GetPlacementState();
            if (callbacks_.on_resize) {
                callbacks_.on_resize(client_width_, client_height_, minimized_);
            }
        }
        return 0;
    }
    case WM_DPICHANGED: {
        const UINT new_dpi = HIWORD(wparam);
        dpi_scale_ = static_cast<float>(new_dpi) / 96.0F;
        if (callbacks_.on_dpi_changed) {
            callbacks_.on_dpi_changed(dpi_scale_);
        }
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT: {
        if (callbacks_.on_paint) {
            callbacks_.on_paint();
        }
        ValidateRect(hwnd, nullptr);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case kWmAppWake: {
        wake_pending_.store(false, std::memory_order_release);
        if (callbacks_.on_wake) {
            callbacks_.on_wake();
        }
        return 0;
    }
    case WM_TIMER: {
        if (wparam == kHoverTimerId) {
            KillTimer(hwnd, kHoverTimerId);
            RequestRedraw();
            return 0;
        }
        if (wparam == kCursorTimerId) {
            if (callbacks_.on_cursor_tick) {
                callbacks_.on_cursor_tick();
            }
            return 0;
        }
        if (wparam == kAnimTimerId) {
            if (callbacks_.on_animation_tick) {
                callbacks_.on_animation_tick();
            }
            return 0;
        }
        break;
    }
    case WM_SETTINGCHANGE: {
        if (callbacks_.on_system_settings_changed) {
            callbacks_.on_system_settings_changed();
        }
        break;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lparam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, CursorResourceFor(cursor_shape_)));
            return TRUE;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (callbacks_.on_mouse_move) {
            callbacks_.on_mouse_move(ExtractX(lparam), ExtractY(lparam));
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: {
        const bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN);
        if (down) {
            SetCapture(hwnd);
        } else {
            ReleaseCapture();
        }
        MouseButton btn = MouseButton::Left;
        if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) {
            btn = MouseButton::Right;
        } else if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) {
            btn = MouseButton::Middle;
        }
        if (callbacks_.on_mouse_button) {
            callbacks_.on_mouse_button(btn, down, ExtractX(lparam), ExtractY(lparam),
                                       IsKeyDown(VK_CONTROL), IsKeyDown(VK_SHIFT));
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{static_cast<LONG>(ExtractX(lparam)), static_cast<LONG>(ExtractY(lparam))};
        ScreenToClient(hwnd, &pt);
        const float delta =
            static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / static_cast<float>(WHEEL_DELTA);
        if (callbacks_.on_mouse_wheel) {
            callbacks_.on_mouse_wheel(delta, static_cast<float>(pt.x), static_cast<float>(pt.y),
                                      IsKeyDown(VK_CONTROL));
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_KEYUP: {
        if (callbacks_.on_key) {
            callbacks_.on_key(static_cast<std::uint32_t>(wparam), msg == WM_KEYDOWN,
                              IsKeyDown(VK_CONTROL), IsKeyDown(VK_SHIFT), IsKeyDown(VK_MENU));
        }
        return 0;
    }
    case WM_CHAR: {
        if (callbacks_.on_char) {
            callbacks_.on_char(static_cast<std::uint32_t>(wparam));
        }
        return 0;
    }
    case WM_DROPFILES: {
        const auto hdrop = reinterpret_cast<HDROP>(wparam);
        const UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFU, nullptr, 0);
        std::vector<std::filesystem::path> paths;
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
            std::wstring buf(len + 1U, L'\0');
            DragQueryFileW(hdrop, i, buf.data(), len + 1U);
            buf.resize(len);
            paths.emplace_back(std::move(buf));
        }
        DragFinish(hdrop);
        if (callbacks_.on_drop_files && !paths.empty()) {
            callbacks_.on_drop_files(std::move(paths));
        }
        return 0;
    }
    case WM_COPYDATA: {
        if (!is_main_window_) {
            return FALSE;
        }
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
        if (cds == nullptr || cds->dwData != kHarbourIpcCopyDataMagic ||
            cds->cbData > kMaxIpcPayloadBytes) {
            return FALSE;
        }
        std::vector<std::string> args;
        if (cds->cbData > 0 && cds->lpData != nullptr) {
            args =
                DecodeIpcArgs(std::string_view(static_cast<const char*>(cds->lpData), cds->cbData));
        }
        ShowAndRestore();
        SetForegroundWindow(hwnd);
        if (callbacks_.on_ipc_args) {
            callbacks_.on_ipc_args(std::move(args));
        }
        return TRUE;
    }
    case kWmTrayCallback: {
        if (lparam == WM_LBUTTONUP || lparam == WM_LBUTTONDBLCLK) {
            ShowAndRestore();
            if (callbacks_.on_tray_activate) {
                callbacks_.on_tray_activate();
            }
        } else if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
            ShowTrayContextMenu();
        }
        return 0;
    }
    case WM_COMMAND: {
        const auto cmd = static_cast<std::uint32_t>(LOWORD(wparam));
        if (cmd == kTrayCmdShow) {
            ShowAndRestore();
        } else if (callbacks_.on_tray_command) {
            callbacks_.on_tray_command(cmd);
        }
        return 0;
    }
    case WM_CLOSE: {
        if (callbacks_.on_close_requested && callbacks_.on_close_requested()) {
            if (is_main_window_) {
                MinimizeToTray();
            }
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY: {
        if (is_main_window_) {
            (void)GetPlacementState();
        }
        RemoveTrayIcon();
        hwnd_ = nullptr;
        auto on_destroyed = std::move(callbacks_.on_destroyed);
        if (on_destroyed) {
            on_destroyed();
        }
        if (is_main_window_) {
            PostQuitMessage(0);
        }
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void Win32Window::AddTrayIcon() noexcept {
    if (tray_added_ || hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kWmTrayCallback;
    static HICON tray_icon = CreateHarbourHicon(GetSystemMetrics(SM_CXSMICON));
    nid.hIcon = tray_icon != nullptr ? tray_icon : LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(nid.szTip, L"Harbour", _TRUNCATE);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        tray_added_ = true;
    }
}

void Win32Window::RemoveTrayIcon() noexcept {
    if (!tray_added_ || hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_added_ = false;
}

void Win32Window::ShowTrayContextMenu() noexcept {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    AppendMenuW(menu, MF_STRING, kTrayCmdShow, L"Show Harbour");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdPauseAll, L"Pause All");
    AppendMenuW(menu, MF_STRING, kTrayCmdResumeAll, L"Resume All");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

} // namespace harbour
