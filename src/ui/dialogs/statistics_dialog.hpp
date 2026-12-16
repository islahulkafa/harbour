#pragma once

#include "session/snapshot.hpp"
#include "ui/layout/theme.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkRect.h"

#include <cstdint>

namespace harbour {

class StatisticsDialog {
public:
    void Open() noexcept;
    void Close() noexcept { open_ = false; }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, const SessionSnapshot* snap);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnKeyDown(std::uint32_t vk);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;
    [[nodiscard]] bool TakeResetRequested() noexcept;

private:
    bool open_{false};
    bool close_hovered_{false};
    bool reset_hovered_{false};
    bool confirm_reset_{false};
    bool reset_requested_{false};
    SkRect close_btn_{};
    SkRect reset_btn_{};
};

} // namespace harbour
