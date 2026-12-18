#include "ui/platform/win32_window.hpp"

#include "ui/layout/ipc_codec.hpp"
#include "ui/platform/com_ptr.hpp"
#include "ui/platform/resource_ids.hpp"
#include "ui/platform/windows_integration.hpp"

#include <algorithm>
#include <cctype>
#include <dwmapi.h>
#include <ole2.h>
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

[[nodiscard]] std::string TrimAscii(std::string_view sv) {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    return std::string(sv);
}

[[nodiscard]] bool StartsWithMagnetCI(std::string_view sv) noexcept {
    constexpr std::string_view kPrefix = "magnet:";
    if (sv.size() < kPrefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < kPrefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(sv[i])) != kPrefix[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::vector<std::filesystem::path> ExtractDropPaths(HDROP hdrop) {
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
    return paths;
}

[[nodiscard]] std::optional<std::string> ExtractDropHint(IDataObject* data_obj) {
    if (data_obj == nullptr) {
        return std::nullopt;
    }
    FORMATETC fmt_drop{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data_obj->QueryGetData(&fmt_drop) == S_OK) {
        STGMEDIUM stg{};
        if (SUCCEEDED(data_obj->GetData(&fmt_drop, &stg)) && stg.hGlobal != nullptr) {
            std::size_t torrent_count = 0U;
            bool has_any = false;
            if (const auto hdrop = static_cast<HDROP>(GlobalLock(stg.hGlobal)); hdrop != nullptr) {
                const auto paths = ExtractDropPaths(hdrop);
                has_any = !paths.empty();
                for (const auto& p : paths) {
                    const auto ext = p.extension().wstring();
                    if (_wcsicmp(ext.c_str(), L".torrent") == 0) {
                        ++torrent_count;
                    }
                }
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            if (torrent_count > 1U) {
                return std::string("Drop .torrent files to add");
            }
            if (torrent_count == 1U) {
                return std::string("Drop .torrent file to add");
            }
            if (has_any) {
                return std::string("Drop file or folder to create a .torrent");
            }
        }
        return std::nullopt;
    }

    FORMATETC fmt_text{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data_obj->QueryGetData(&fmt_text) == S_OK) {
        STGMEDIUM stg{};
        if (SUCCEEDED(data_obj->GetData(&fmt_text, &stg)) && stg.hGlobal != nullptr) {
            bool is_magnet = false;
            if (const auto* w = static_cast<const wchar_t*>(GlobalLock(stg.hGlobal));
                w != nullptr) {
                const std::string utf8 = TrimAscii(WideToUtf8(w));
                is_magnet = StartsWithMagnetCI(utf8);
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            if (is_magnet) {
                return std::string("Drop magnet link to add");
            }
        }
    }
    return std::nullopt;
}

class HarbourDropTarget final : public IDropTarget {
public:
    HarbourDropTarget(std::function<void(std::vector<std::filesystem::path>)>& on_files,
                      std::function<void(std::string)>& on_text,
                      std::function<void(bool, std::string)>& on_drag_state) noexcept
        : on_files_(on_files), on_text_(on_text), on_drag_state_(on_drag_state) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ref_count_.fetch_add(1U, std::memory_order_relaxed) + 1U;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = ref_count_.fetch_sub(1U, std::memory_order_acq_rel) - 1U;
        if (next == 0U) {
            delete this;
        }
        return next;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data_obj, DWORD, POINTL,
                                        DWORD* pdw_effect) override {
        if (pdw_effect == nullptr) {
            return E_INVALIDARG;
        }
        active_hint_ = ExtractDropHint(data_obj);
        if (active_hint_.has_value()) {
            *pdw_effect = DROPEFFECT_COPY;
            if (on_drag_state_) {
                on_drag_state_(true, *active_hint_);
            }
        } else {
            *pdw_effect = DROPEFFECT_NONE;
            if (on_drag_state_) {
                on_drag_state_(false, {});
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* pdw_effect) override {
        if (pdw_effect == nullptr) {
            return E_INVALIDARG;
        }
        *pdw_effect = active_hint_.has_value() ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        active_hint_.reset();
        if (on_drag_state_) {
            on_drag_state_(false, {});
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data_obj, DWORD, POINTL,
                                   DWORD* pdw_effect) override {
        active_hint_.reset();
        if (on_drag_state_) {
            on_drag_state_(false, {});
        }
        if (data_obj == nullptr || pdw_effect == nullptr) {
            return E_INVALIDARG;
        }

        FORMATETC fmt_drop{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (data_obj->QueryGetData(&fmt_drop) == S_OK) {
            STGMEDIUM stg{};
            if (SUCCEEDED(data_obj->GetData(&fmt_drop, &stg)) && stg.hGlobal != nullptr) {
                std::vector<std::filesystem::path> paths;
                if (const auto hdrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
                    hdrop != nullptr) {
                    paths = ExtractDropPaths(hdrop);
                    GlobalUnlock(stg.hGlobal);
                }
                ReleaseStgMedium(&stg);
                if (!paths.empty() && on_files_) {
                    on_files_(std::move(paths));
                    *pdw_effect = DROPEFFECT_COPY;
                    return S_OK;
                }
            }
        }

        FORMATETC fmt_text{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (data_obj->QueryGetData(&fmt_text) == S_OK) {
            STGMEDIUM stg{};
            if (SUCCEEDED(data_obj->GetData(&fmt_text, &stg)) && stg.hGlobal != nullptr) {
                std::string text;
                if (const auto* w = static_cast<const wchar_t*>(GlobalLock(stg.hGlobal));
                    w != nullptr) {
                    text = TrimAscii(WideToUtf8(w));
                    GlobalUnlock(stg.hGlobal);
                }
                ReleaseStgMedium(&stg);
                if (StartsWithMagnetCI(text) && on_text_) {
                    on_text_(std::move(text));
                    *pdw_effect = DROPEFFECT_COPY;
                    return S_OK;
                }
            }
        }

        *pdw_effect = DROPEFFECT_NONE;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_count_{1};
    std::optional<std::string> active_hint_;
    std::function<void(std::vector<std::filesystem::path>)>& on_files_;
    std::function<void(std::string)>& on_text_;
    std::function<void(bool, std::string)>& on_drag_state_;
};

} // namespace

Win32Window::Win32Window() = default;

Win32Window::~Win32Window() noexcept { Destroy(); }

bool Win32Window::Create(const std::wstring& title, int width, int height, Win32Callbacks callbacks,
                         Win32WindowOptions options) {
    callbacks_ = std::move(callbacks);
    is_main_window_ = options.is_main_window;
    min_width_ = options.min_width;
    min_height_ = options.min_height;

    if (is_main_window_) {
        const HRESULT com_hr = OleInitialize(nullptr);
        if (SUCCEEDED(com_hr)) {
            com_initialized_ = true;
        }

        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC | CS_DBLCLKS;
    wc.lpfnWndProc = &Win32Window::WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    auto load_app_icon = [&](int cx, int cy) -> HICON {
        HICON res = static_cast<HICON>(
            LoadImageW(instance, MAKEINTRESOURCEW(IDI_HARBOUR_APP), IMAGE_ICON, cx, cy, 0));
        return res != nullptr ? res : CreateHarbourHicon(cx);
    };
    static HICON app_icon_lg =
        load_app_icon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
    static HICON app_icon_sm =
        load_app_icon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    wc.hIcon = app_icon_lg != nullptr ? app_icon_lg : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = app_icon_sm != nullptr ? app_icon_sm : LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    if (is_main_window_ && taskbar_btn_created_msg_ == 0U) {
        taskbar_btn_created_msg_ = RegisterWindowMessageW(L"TaskbarButtonCreated");
    }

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
                            options.owner, nullptr, instance, this);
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
        auto* dt = new HarbourDropTarget(callbacks_.on_drop_files, callbacks_.on_drop_text,
                                         callbacks_.on_drag_state);
        if (SUCCEEDED(RegisterDragDrop(hwnd_, dt))) {
            drop_target_ = dt;
        } else {
            dt->Release();
            DragAcceptFiles(hwnd_, TRUE);
        }
        instance_tag_ = L"Harbour.Instance" + options.instance_key;
        if (!SetPropW(hwnd_, instance_tag_.c_str(), hwnd_)) {
            Destroy();
            return false;
        }
        AddTrayIcon();
    }
    SetDarkTitleBar(options.dark_title_bar);

    if (!options.start_hidden || !tray_added_) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
    return true;
}

void Win32Window::Destroy() noexcept {
    RemoveTrayIcon();
    if (drop_target_ != nullptr) {
        if (hwnd_ != nullptr) {
            RevokeDragDrop(hwnd_);
        }
        drop_target_->Release();
        drop_target_ = nullptr;
    }
    taskbar_list_.Reset();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (com_initialized_) {
        OleUninitialize();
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
        SetTimer(hwnd_, kAnimTimerId, 16, nullptr);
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
    RECT target{state.x, state.y,
                state.x + std::max(static_cast<int>(640.0F * dpi_scale_), state.width),
                state.y + std::max(static_cast<int>(420.0F * dpi_scale_), state.height)};
    HMONITOR mon = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        const LONG min_w = static_cast<LONG>(640.0F * dpi_scale_);
        const LONG min_h = static_cast<LONG>(420.0F * dpi_scale_);
        const LONG work_w = std::max(min_w, mi.rcWork.right - mi.rcWork.left);
        const LONG work_h = std::max(min_h, mi.rcWork.bottom - mi.rcWork.top);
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

bool Win32Window::SetClipboardWatcherEnabled(bool enabled) noexcept {
    if (enabled != watching_clipboard_) {
        if (!hwnd_ ||
            !(enabled ? AddClipboardFormatListener(hwnd_) : RemoveClipboardFormatListener(hwnd_))) {
            return false;
        }
        watching_clipboard_ = enabled;
    }
    return true;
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
    case WM_GETMINMAXINFO: {
        if (min_width_ > 0 || min_height_ > 0) {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lparam);
            const UINT dpi = hwnd != nullptr ? GetDpiForWindow(hwnd) : 96U;
            const float scale = static_cast<float>(dpi) / 96.0F;
            RECT r{0, 0, static_cast<LONG>(static_cast<float>(min_width_) * scale),
                   static_cast<LONG>(static_cast<float>(min_height_) * scale)};
            const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            AdjustWindowRectExForDpi(&r, style, FALSE, ex_style, dpi);
            if (min_width_ > 0) {
                mmi->ptMinTrackSize.x = r.right - r.left;
            }
            if (min_height_ > 0) {
                mmi->ptMinTrackSize.y = r.bottom - r.top;
            }
            return 0;
        }
        break;
    }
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
        }
        if (callbacks_.on_exit_size_move) {
            callbacks_.on_exit_size_move();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        const UINT new_dpi = HIWORD(wparam);
        dpi_scale_ = static_cast<float>(new_dpi) / 96.0F;
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (callbacks_.on_dpi_changed) {
            callbacks_.on_dpi_changed(dpi_scale_);
        }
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
        if (!mouse_tracking_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            if (TrackMouseEvent(&tme) != FALSE) {
                mouse_tracking_ = true;
            }
        }
        if (callbacks_.on_mouse_move) {
            callbacks_.on_mouse_move(ExtractX(lparam), ExtractY(lparam));
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        mouse_tracking_ = false;
        if (callbacks_.on_mouse_leave) {
            callbacks_.on_mouse_leave();
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK:
        if (callbacks_.on_mouse_double_click &&
            callbacks_.on_mouse_double_click(MouseButton::Left, ExtractX(lparam),
                                             ExtractY(lparam))) {
            return 0;
        }
        return HandleMessage(hwnd, WM_LBUTTONDOWN, wparam, lparam);
    case WM_RBUTTONDBLCLK:
        return HandleMessage(hwnd, WM_RBUTTONDOWN, wparam, lparam);
    case WM_MBUTTONDBLCLK:
        return HandleMessage(hwnd, WM_MBUTTONDOWN, wparam, lparam);
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: {
        const bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN);
        if (down) {
            SetCapture(hwnd);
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
        if (!down && GetCapture() == hwnd) {
            ReleaseCapture();
        }
        return 0;
    }
    case WM_CAPTURECHANGED: {
        if (reinterpret_cast<HWND>(lparam) != hwnd && callbacks_.on_capture_lost) {
            callbacks_.on_capture_lost();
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
    case WM_CLIPBOARDUPDATE: {
        if (watching_clipboard_ && callbacks_.on_clipboard_update &&
            IsClipboardFormatAvailable(CF_UNICODETEXT)) {
            DWORD pid = 0;
            if (const HWND owner = GetClipboardOwner()) {
                GetWindowThreadProcessId(owner, &pid);
            }
            if (pid != GetCurrentProcessId()) {
                callbacks_.on_clipboard_update();
            }
        }
        return 0;
    }
    case WM_DESTROY: {
        (void)SetClipboardWatcherEnabled(false);
        if (!instance_tag_.empty()) {
            RemovePropW(hwnd, instance_tag_.c_str());
        }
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
        if (is_main_window_ && taskbar_btn_created_msg_ != 0U && msg == taskbar_btn_created_msg_) {
            if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_ITaskbarList3, taskbar_list_.PutVoid()))) {
                if (SUCCEEDED(taskbar_list_->HrInit())) {
                    SetTaskbarProgress(progress_.mode, progress_.completed, progress_.total);
                } else {
                    taskbar_list_.Reset();
                }
            }
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void Win32Window::SetTaskbarProgress(TaskbarProgressMode mode, std::uint64_t completed,
                                     std::uint64_t total) noexcept {
    progress_ = {mode, completed, total};
    if (!taskbar_list_ || hwnd_ == nullptr) {
        return;
    }
    TBPFLAG flag = TBPF_NOPROGRESS;
    switch (mode) {
    case TaskbarProgressMode::None:
        flag = TBPF_NOPROGRESS;
        break;
    case TaskbarProgressMode::Normal:
        flag = TBPF_NORMAL;
        break;
    case TaskbarProgressMode::Paused:
        flag = TBPF_PAUSED;
        break;
    case TaskbarProgressMode::Error:
        flag = TBPF_ERROR;
        break;
    }
    if (mode != TaskbarProgressMode::None && total > 0ULL) {
        (void)taskbar_list_->SetProgressValue(hwnd_, completed, total);
    }
    (void)taskbar_list_->SetProgressState(hwnd_, flag);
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
    static HICON tray_icon = static_cast<HICON>(
        LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_HARBOUR_APP), IMAGE_ICON,
                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (tray_icon == nullptr) {
        tray_icon = CreateHarbourHicon(GetSystemMetrics(SM_CXSMICON));
    }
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
    AppendMenuW(menu, MF_STRING | (tray_alt_speed_checked_ ? MF_CHECKED : MF_UNCHECKED),
                kTrayCmdToggleAltSpeed, L"Alternative Speed Limits");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

} // namespace harbour
