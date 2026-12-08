#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"
#include "ui/theme.hpp"
#include "ui/widget_state.hpp"
#include "ui/win32_window.hpp"

namespace harbour {

struct LabelSubmission {
    bool is_category{false};
    std::string name;
    std::filesystem::path save_path;
};

class LabelDialog {
public:
    void OpenCategory(std::filesystem::path default_save_dir = {});
    void OpenTag();
    void Close() noexcept { open_ = false; }

    [[nodiscard]] bool IsOpen() const noexcept { return open_; }
    [[nodiscard]] bool IsCategoryMode() const noexcept { return is_category_; }

    void Draw(
        SkCanvas* canvas,
        float win_w,
        float win_h,
        const SkFont& body_font,
        const ThemePalette& palette,
        bool cursor_visible
    );

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(
        float x,
        float y,
        const std::function<std::optional<std::filesystem::path>()>& pick_folder
    );
    bool OnKeyDown(
        std::uint32_t vk,
        bool ctrl,
        bool shift,
        const std::function<std::string()>& get_clipboard
    );
    bool OnChar(std::uint32_t codepoint);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<LabelSubmission> TakeSubmission();

private:
    void TrySubmit();

    bool open_{false};
    bool is_category_{true};
    TextInputState name_input_;
    TextInputState path_input_;
    std::string error_text_;
    std::optional<LabelSubmission> result_;

    SkRect name_rect_{};
    SkRect path_rect_{};
    SkRect browse_btn_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
};

} // namespace harbour
