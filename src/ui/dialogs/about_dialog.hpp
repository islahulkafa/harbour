#pragma once

#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace harbour {

class AboutDialog {
public:
    enum class Action { None, Close, CopyInfo, CheckUpdates, OpenSource };

    static constexpr std::string_view kSourceUrl = "https://github.com/islahulkafa/harbour";

    void Open() noexcept;
    void Close() noexcept { open_ = false; }

    [[nodiscard]] bool IsOpen() const noexcept { return open_; }
    [[nodiscard]] static std::string BuildSystemInfoText();
    void MarkCopied() noexcept;

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette);

    bool OnMouseMove(float x, float y);
    [[nodiscard]] Action OnMouseDown(float x, float y);
    void OnMouseUp() noexcept { license_scroll_.EndScrollbarDrag(); }
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(std::uint32_t vk);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

private:
    enum class HoverTarget { None, Ok, CopyInfo, CheckUpdates, SourceLink, Back, LibraryRow };

    void DrawMainView(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                      const ThemePalette& palette);
    void DrawLicenseView(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                         const ThemePalette& palette);

    bool open_{false};
    std::optional<std::size_t> selected_lib_;
    HoverTarget hovered_{HoverTarget::None};
    std::size_t hovered_lib_{0};
    std::chrono::steady_clock::time_point copied_until_{};

    ScrollState license_scroll_;
    SkRect license_area_{};
    SkRect back_btn_{};
    SkRect ok_btn_{};
    SkRect copy_btn_{};
    SkRect update_btn_{};
    SkRect source_link_{};
    std::vector<SkRect> lib_rects_;
};

} // namespace harbour
