#include "ui/dialogs/about_dialog.hpp"

#include "core/version.hpp"
#include "ui/widgets/widgets.hpp"

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

void AboutDialog::Open() noexcept {
    open_ = true;
    ok_hovered_ = false;
}

void AboutDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const SkFont& header_font,
                       const SkFont& body_font, const SkFont& small_font,
                       const ThemePalette& palette) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(palette.bg_surface));

    DrawTextBox(canvas, "Harbour", header_font, palette.text_primary,
                SkRect::MakeXYWH(24.0F, 20.0F, win_w - 48.0F, 26.0F));
    DrawTextBox(canvas, std::string("Version ") + std::string(CoreVersion()), body_font,
                palette.accent_primary, SkRect::MakeXYWH(24.0F, 50.0F, win_w - 48.0F, 22.0F));
    DrawTextBox(canvas, "C++23 Desktop Torrent Client (v1 / v2 / Hybrid)", body_font,
                palette.text_secondary, SkRect::MakeXYWH(24.0F, 82.0F, win_w - 48.0F, 22.0F));
    DrawTextBox(canvas, "Win32, Direct3D 12, Skia, Yoga Flexbox", small_font, palette.text_muted,
                SkRect::MakeXYWH(24.0F, 108.0F, win_w - 48.0F, 20.0F));

    ok_btn_ = SkRect::MakeXYWH(win_w - 108.0F, win_h - 50.0F, 84.0F, 32.0F);
    DrawToolbarButton(canvas, ok_btn_, "OK", body_font, palette, ok_hovered_, false, true, true);
}

bool AboutDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    const bool hovered = ok_btn_.contains(x, y);
    if (hovered != ok_hovered_) {
        ok_hovered_ = hovered;
        return true;
    }
    return false;
}

bool AboutDialog::OnMouseDown(float x, float y) {
    if (!open_) {
        return false;
    }
    if (ok_btn_.contains(x, y)) {
        Close();
        return true;
    }
    return false;
}

bool AboutDialog::OnKeyDown(std::uint32_t vk) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE || vk == VK_RETURN) {
        Close();
        return true;
    }
    return false;
}

CursorShape AboutDialog::CursorForPoint(float x, float y) const noexcept {
    if (open_ && ok_btn_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

} // namespace harbour
