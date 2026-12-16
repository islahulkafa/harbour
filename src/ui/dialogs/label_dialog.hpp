#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

namespace harbour {

enum class LabelDialogMode { Category, Tag, RenameTorrent, RenameFile };

struct LabelSubmission {
    LabelDialogMode mode{LabelDialogMode::Category};
    std::string name;
    std::filesystem::path save_path;
    std::uint32_t torrent_id{0};
    std::optional<std::size_t> file_index;
};

class LabelDialog {
public:
    void OpenCategory(std::filesystem::path default_save_dir = {});
    void OpenTag();
    void OpenRename(std::string initial_name, std::uint32_t torrent_id,
                    std::optional<std::size_t> file_index = std::nullopt);
    void Close() noexcept { open_ = false; }

    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y,
                     const std::function<std::optional<std::filesystem::path>()>& pick_folder);
    void OnMouseUp() noexcept {
        name_input_.mouse_selecting = false;
        path_input_.mouse_selecting = false;
    }
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                   const std::function<std::string()>& get_clipboard,
                   const std::function<void(std::string_view)>& set_clipboard = {});
    bool OnChar(std::uint32_t codepoint);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<LabelSubmission> TakeSubmission();

private:
    void TrySubmit();

    bool open_{false};
    LabelDialogMode mode_{LabelDialogMode::Category};
    bool is_category_{true};
    std::uint32_t target_torrent_id_{0};
    std::optional<std::size_t> target_file_index_;
    TextInputState name_input_;
    TextInputState path_input_;
    std::string error_text_;
    std::optional<LabelSubmission> result_;
    SkFont input_font_{};

    SkRect name_rect_{};
    SkRect path_rect_{};
    SkRect browse_btn_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
};

} // namespace harbour
