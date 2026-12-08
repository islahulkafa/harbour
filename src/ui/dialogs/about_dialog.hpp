#pragma once

#include "ui/layout/theme.hpp"
#include "ui/platform/win32_window.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>

namespace harbour {

class AboutDialog {
public:
    void Open() noexcept;
    void Close() noexcept { open_ = false; }

    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const SkFont& header_font,
              const SkFont& body_font, const SkFont& small_font, const ThemePalette& palette);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnKeyDown(std::uint32_t vk);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

private:
    bool open_{false};
    bool ok_hovered_{false};
    SkRect ok_btn_{};
};

} // namespace harbour
