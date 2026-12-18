#pragma once

#include "session/settings.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/update_checker.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkRect.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace harbour {

class UpdateDialog {
public:
    enum class State { Checking, UpToDate, UpdateAvailable, Error };

    using OpenUrlCallback = std::function<void(std::string_view)>;

    ~UpdateDialog();

    void SetWakeCallback(std::function<void()> cb);
    void Open(const SessionSettings& settings,
              std::optional<GitHubReleaseInfo> preloaded = std::nullopt);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return open_.load(); }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y, const OpenUrlCallback& open_url);
    void OnMouseUp() noexcept { notes_scroll_.EndScrollbarDrag(); }
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(std::uint32_t vk);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

private:
    void StartCheck();
    void CancelWorker() noexcept;

    std::atomic<bool> open_{false};
    SessionSettings settings_{};
    std::function<void()> wake_cb_;
    std::jthread worker_;

    mutable std::mutex state_mutex_;
    State state_{State::Checking};
    std::optional<GitHubReleaseInfo> release_;
    std::string error_text_;
    std::vector<MarkdownBlock> note_blocks_;

    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    ScrollState notes_scroll_;
    SkRect notes_rect_{};
    SkRect download_btn_{};
    SkRect release_page_btn_{};
    SkRect recheck_btn_{};
    SkRect close_btn_{};
};

} // namespace harbour
