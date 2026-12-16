#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ui/layout/widget_state.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "ui/platform/com_ptr.hpp"

struct ITaskbarList3;
struct IDropTarget;

namespace harbour {

enum class MouseButton { Left, Right, Middle };
enum class CursorShape { Arrow, Hand, IBeam, SizeWE, SizeNS };

struct WindowPlacementState {
    int x{0};
    int y{0};
    int width{1280};
    int height{760};
    bool maximized{false};
};

inline constexpr std::uint32_t kTrayCmdShow = 1001;
inline constexpr std::uint32_t kTrayCmdPauseAll = 1002;
inline constexpr std::uint32_t kTrayCmdResumeAll = 1003;
inline constexpr std::uint32_t kTrayCmdExit = 1004;
inline constexpr std::uint32_t kTrayCmdToggleAltSpeed = 1005;

struct Win32Callbacks {
    std::function<void(int width, int height, bool minimized)> on_resize;
    std::function<void()> on_exit_size_move;
    std::function<void(float dpi_scale)> on_dpi_changed;
    std::function<void()> on_paint;
    std::function<void()> on_wake;
    std::function<void()> on_cursor_tick;
    std::function<void()> on_animation_tick;
    std::function<void()> on_system_settings_changed;
    std::function<void(float x, float y)> on_mouse_move;
    std::function<void()> on_mouse_leave;
    std::function<void(MouseButton btn, bool down, float x, float y, bool ctrl, bool shift)>
        on_mouse_button;
    std::function<bool(MouseButton, float, float)> on_mouse_double_click;
    std::function<void()> on_clipboard_update;
    std::function<void()> on_capture_lost;
    std::function<void(float delta_y, float x, float y, bool ctrl)> on_mouse_wheel;
    std::function<void(std::uint32_t vk, bool down, bool ctrl, bool shift, bool alt)> on_key;
    std::function<void(std::uint32_t codepoint)> on_char;
    std::function<void(std::vector<std::filesystem::path>)> on_drop_files;
    std::function<void(std::string text)> on_drop_text;
    std::function<void(bool active, std::string hint)> on_drag_state;
    std::function<void(std::vector<std::string>)> on_ipc_args;
    std::function<void()> on_tray_activate;
    std::function<void(std::uint32_t command_id)> on_tray_command;
    std::function<bool()> on_close_requested;
    std::function<void()> on_destroyed;
};

struct Win32WindowOptions {
    bool is_main_window{true};
    bool resizable{true};
    HWND owner{nullptr};
    bool start_hidden{false};
    bool dark_title_bar{true};
    int min_width{0};
    int min_height{0};
    std::wstring instance_key{};
};

class Win32Window {
public:
    Win32Window();
    ~Win32Window() noexcept;

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;
    Win32Window(Win32Window&&) = delete;
    Win32Window& operator=(Win32Window&&) = delete;

    bool Create(const std::wstring& title, int width, int height, Win32Callbacks callbacks,
                Win32WindowOptions options = {});
    void Destroy() noexcept;

    int RunMessageLoop();

    void RequestRedraw() noexcept;
    void PostWake() noexcept;
    void ScheduleHoverTimer(std::uint32_t delay_ms) noexcept;
    void CancelHoverTimer() noexcept;
    void ResetCursorTimer(std::uint32_t interval_ms) noexcept;
    void SetAnimationActive(bool active) noexcept;
    [[nodiscard]] bool IsAnimationActive() const noexcept { return anim_timer_active_; }
    [[nodiscard]] static bool SystemAnimationsEnabled() noexcept;
    void SetDarkTitleBar(bool dark) noexcept;
    void SetWindowTitle(const std::wstring& title) noexcept;
    void SetCursorShape(CursorShape shape) noexcept;
    [[nodiscard]] WindowPlacementState GetPlacementState() const noexcept;
    void RestorePlacementState(const WindowPlacementState& state) noexcept;
    void MinimizeToTray() noexcept;
    void ShowAndRestore() noexcept;
    void ShowTrayBalloon(const std::wstring& title, const std::wstring& message) noexcept;
    void SetTrayAltSpeedChecked(bool checked) noexcept { tray_alt_speed_checked_ = checked; }
    void SetTaskbarProgress(TaskbarProgressMode mode, std::uint64_t completed,
                            std::uint64_t total) noexcept;
    [[nodiscard]] bool SetClipboardWatcherEnabled(bool enabled) noexcept;
    void RequestQuit() noexcept;

    [[nodiscard]] HWND Hwnd() const noexcept { return hwnd_; }
    [[nodiscard]] int ClientWidth() const noexcept { return client_width_; }
    [[nodiscard]] int ClientHeight() const noexcept { return client_height_; }
    [[nodiscard]] float DpiScale() const noexcept { return dpi_scale_; }
    [[nodiscard]] bool IsMinimized() const noexcept { return minimized_; }

    [[nodiscard]] static std::optional<std::filesystem::path> OpenTorrentFileDialog(HWND owner);
    [[nodiscard]] static std::optional<std::filesystem::path>
    SaveTorrentFileDialog(HWND owner, const std::wstring& default_name);
    [[nodiscard]] static std::optional<std::filesystem::path>
    SaveFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter_name,
                   const wchar_t* filter_spec, const wchar_t* default_ext,
                   const std::wstring& default_name);
    [[nodiscard]] static std::optional<std::filesystem::path> BrowseFolderDialog(HWND owner);
    [[nodiscard]] static std::optional<std::filesystem::path>
    BrowseFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter_name,
                     const wchar_t* filter_spec);
    [[nodiscard]] static std::string GetClipboardText(HWND owner);
    static void SetClipboardText(HWND owner, std::string_view utf8);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void AddTrayIcon() noexcept;
    void RemoveTrayIcon() noexcept;
    void ShowTrayContextMenu() noexcept;

    HWND hwnd_{nullptr};
    Win32Callbacks callbacks_{};
    int client_width_{0};
    int client_height_{0};
    int min_width_{0};
    int min_height_{0};
    float dpi_scale_{1.0F};
    CursorShape cursor_shape_{CursorShape::Arrow};
    bool minimized_{false};
    bool is_main_window_{true};
    bool anim_timer_active_{false};
    bool mouse_tracking_{false};
    bool tray_added_{false};
    bool tray_alt_speed_checked_{false};
    bool com_initialized_{false};
    UINT taskbar_btn_created_msg_{0};
    ComPtr<ITaskbarList3> taskbar_list_;
    TaskbarProgressSummary progress_{};
    bool watching_clipboard_{false};
    std::wstring instance_tag_;
    IDropTarget* drop_target_{nullptr};
    mutable WindowPlacementState last_placement_{};
    mutable bool has_last_placement_{false};
    std::atomic<bool> wake_pending_{false};
};

} // namespace harbour
