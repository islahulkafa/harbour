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

void AboutDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                       const ThemePalette& palette) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    const SkRect badge = SkRect::MakeXYWH(body.left(), body.top() + 2.0F, 42.0F, 42.0F);
    DrawHarbourLogo(canvas, badge, palette);

    const float hdr_x = badge.right() + 12.0F;
    const float hdr_w = std::max(80.0F, body.right() - hdr_x);
    DrawTextBox(canvas, "Harbour", fonts.header, palette.text_primary,
                SkRect::MakeXYWH(hdr_x, body.top() + 2.0F, hdr_w, 22.0F));
    DrawTextBox(canvas, std::string("Version ") + std::string(CoreVersion()), fonts.small,
                palette.text_accent, SkRect::MakeXYWH(hdr_x, body.top() + 24.0F, hdr_w, 16.0F));

    const SkRect info_box =
        SkRect::MakeLTRB(body.left(), badge.bottom() + 12.0F, body.right(), body.bottom());
    DrawGroupBox(canvas, info_box, "About", fonts.body, palette);

    const float kx = info_box.left() + DialogMetrics::kGroupPad;
    const float kw = 72.0F;
    const float vx = kx + kw + 8.0F;
    const float vw = std::max(60.0F, info_box.right() - DialogMetrics::kGroupPad - vx);
    float iy = info_box.top() + DialogMetrics::kGroupTopOffset + 2.0F;

    auto draw_kv = [&](std::string_view key, std::string_view val) {
        DrawTextBox(canvas, key, fonts.small, palette.text_muted,
                    SkRect::MakeXYWH(kx, iy, kw, 18.0F));
        DrawTextBox(canvas, val, fonts.small, palette.text_primary,
                    SkRect::MakeXYWH(vx, iy, vw, 18.0F), TextAlign::Left, true);
        iy += 22.0F;
    };
    draw_kv("Engine", "C++23 BitTorrent Client (v1 / v2 / Hybrid)");
    draw_kv("Renderer", "Win32, Direct3D 12, Skia, Yoga Flexbox");
    draw_kv("Protocols", "TCP, uTP (BEP 29), DHT, PEX, LSD, MSE/RC4");
    draw_kv("License", "GNU GPL v3.0+ (GPL-3.0-or-later)");

    const auto [_, ok_r] = ComputeDialogFooterButtons(win_w, win_h, 88.0F, 0.0F);
    ok_btn_ = ToSkRect(ok_r);
    DrawClassicDialogFooter(canvas, win_w, win_h, palette);
    DrawToolbarButton(canvas, ok_btn_, "OK", fonts.body, palette, ok_hovered_, false, true, true);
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
