#include "ui/widgets/widgets.hpp"

#include "include/core/SkFontMetrics.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"

#include <algorithm>
#include <cstdio>

namespace harbour {

namespace {

[[nodiscard]] float BaselineY(const SkFont& font, SkRect rect) noexcept {
    SkFontMetrics metrics{};
    font.getMetrics(&metrics);
    const float text_h = metrics.fDescent - metrics.fAscent;
    return rect.y() + (rect.height() - text_h) * 0.5F - metrics.fAscent;
}

} // namespace

std::string EllipsizeText(std::string_view text, const SkFont& font, float max_width) {
    if (text.empty() || max_width <= 4.0F) {
        return {};
    }
    const float full_w = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
    if (full_w <= max_width) {
        return std::string(text);
    }
    static constexpr std::string_view kEllipsis = "...";
    const float ell_w = font.measureText(kEllipsis.data(), kEllipsis.size(), SkTextEncoding::kUTF8);
    if (ell_w >= max_width) {
        return {};
    }
    std::size_t lo = 0;
    std::size_t hi = text.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo + 1U) / 2U;
        std::size_t safe_mid = mid;
        while (safe_mid > 0 && (static_cast<unsigned char>(text[safe_mid]) & 0xC0U) == 0x80U) {
            --safe_mid;
        }
        const float w = font.measureText(text.data(), safe_mid, SkTextEncoding::kUTF8) + ell_w;
        if (w <= max_width) {
            lo = std::max(lo + 1U, safe_mid);
        } else {
            hi = safe_mid > 0 ? safe_mid - 1U : 0;
        }
    }
    while (lo > 0 && (static_cast<unsigned char>(text[lo]) & 0xC0U) == 0x80U) {
        --lo;
    }
    std::string out(text.substr(0, lo));
    out.append(kEllipsis);
    return out;
}

void DrawTextBox(SkCanvas* canvas, std::string_view text, const SkFont& font, ColorRgba color,
                 SkRect rect, TextAlign align, bool ellipsize) {
    if (canvas == nullptr || text.empty() || rect.width() <= 1.0F) {
        return;
    }
    std::string shown = ellipsize ? EllipsizeText(text, font, rect.width()) : std::string(text);
    if (shown.empty()) {
        return;
    }
    const float w = font.measureText(shown.data(), shown.size(), SkTextEncoding::kUTF8);
    float x = rect.x();
    if (align == TextAlign::Center) {
        x = rect.x() + std::max(0.0F, (rect.width() - w) * 0.5F);
    } else if (align == TextAlign::Right) {
        x = rect.right() - w;
    }
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(ToSkColor(color));
    canvas->drawSimpleText(shown.data(), shown.size(), SkTextEncoding::kUTF8, x,
                           BaselineY(font, rect), font, paint);
}

void DrawToolbarButton(SkCanvas* canvas, SkRect rect, std::string_view label, const SkFont& font,
                       const ThemePalette& palette, bool hovered, bool active, bool enabled,
                       bool primary, bool destructive) {
    if (canvas == nullptr) {
        return;
    }
    ColorRgba bg = palette.bg_elevated;
    ColorRgba fg = palette.text_primary;
    ColorRgba border = palette.border_strong;

    if (destructive) {
        bg = palette.bg_destructive;
        fg = palette.text_on_accent;
        border = palette.bg_destructive;
    } else if (primary) {
        bg = palette.accent_primary;
        fg = palette.text_on_accent;
        border = palette.accent_primary;
    } else if (active) {
        bg = palette.bg_selected;
        fg = palette.text_on_accent;
        border = palette.accent_primary;
    }
    if (hovered && enabled) {
        if (destructive) {
            bg = LerpColor(palette.bg_destructive, {0, 0, 0, 255}, 0.14F);
            border = bg;
        } else if (primary) {
            bg = LerpColor(palette.accent_primary, palette.text_on_accent, 0.10F);
            border = bg;
        } else {
            bg = LerpColor(palette.bg_elevated, palette.text_primary, 0.06F);
            border = palette.accent_primary;
        }
    }
    if (!enabled) {
        fg = palette.text_muted;
        bg = palette.bg_surface;
        border = palette.border_subtle;
    }

    const SkRRect rrect = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(ToSkColor(bg));
    canvas->drawRRect(rrect, fill);

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(border));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), stroke);

    SkRect text_rect = rect;
    text_rect.inset(10.0F, 0.0F);
    DrawTextBox(canvas, label, font, fg, text_rect, TextAlign::Center, true);
}

void DrawIconButton(SkCanvas* canvas, SkRect rect, IconId icon, const ThemePalette& palette,
                    bool hovered, bool active, bool enabled, bool primary, float hover_t,
                    std::optional<ColorRgba> icon_color) {
    if (canvas == nullptr) {
        return;
    }
    const float ht = hover_t >= 0.0F ? std::clamp(hover_t, 0.0F, 1.0F) : (hovered ? 1.0F : 0.0F);
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);

    if (primary) {
        SkPaint fill;
        fill.setAntiAlias(true);
        ColorRgba bg = palette.accent_primary;
        if (!enabled) {
            bg.a = 120;
        } else if (ht > 0.01F) {
            bg = LerpColor(palette.accent_primary, palette.text_on_accent, 0.10F * ht);
        }
        fill.setColor(ToSkColor(bg));
        canvas->drawRRect(rrect, fill);
    } else if (active) {
        SkPaint fill;
        fill.setAntiAlias(true);
        fill.setColor(ToSkColor(palette.bg_elevated));
        canvas->drawRRect(rrect, fill);

        SkRect br = rect;
        br.inset(0.5F, 0.5F);
        SkPaint border;
        border.setAntiAlias(true);
        border.setStyle(SkPaint::kStroke_Style);
        border.setStrokeWidth(1.0F);
        border.setColor(ToSkColor(palette.border_strong));
        canvas->drawRRect(SkRRect::MakeRectXY(br, 2.0F, 2.0F), border);
    } else if (enabled && ht > 0.01F) {
        SkPaint fill;
        fill.setAntiAlias(true);
        fill.setColor(ToSkColor(palette.bg_elevated, static_cast<std::uint8_t>(255.0F * ht)));
        canvas->drawRRect(rrect, fill);

        SkRect br = rect;
        br.inset(0.5F, 0.5F);
        SkPaint border;
        border.setAntiAlias(true);
        border.setStyle(SkPaint::kStroke_Style);
        border.setStrokeWidth(1.0F);
        border.setColor(ToSkColor(palette.border_strong, static_cast<std::uint8_t>(220.0F * ht)));
        canvas->drawRRect(SkRRect::MakeRectXY(br, 2.0F, 2.0F), border);
    }

    ColorRgba fg = primary ? palette.text_on_accent
                           : (icon_color.has_value()
                                  ? *icon_color
                                  : (active ? palette.accent_primary : palette.text_primary));
    if (!enabled) {
        fg = palette.text_muted;
        fg.a = 115;
    }

    const float icon_sz = std::clamp(std::min(rect.width(), rect.height()) * 0.62F, 14.0F, 24.0F);
    const SkRect icon_box = SkRect::MakeXYWH(rect.centerX() - icon_sz * 0.5F,
                                             rect.centerY() - icon_sz * 0.5F, icon_sz, icon_sz);
    DrawIcon(canvas, icon, icon_box, fg, icon_sz >= 20.0F ? 1.8F : 1.6F);
}

void DrawGroupBox(SkCanvas* canvas, SkRect rect, std::string_view title, const SkFont& font,
                  const ThemePalette& palette) {
    if (canvas == nullptr || rect.width() < 24.0F || rect.height() < 20.0F) {
        return;
    }
    SkRect box = rect;
    box.fTop += 7.0F;
    box.inset(0.5F, 0.5F);

    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(SkRRect::MakeRectXY(box, 2.0F, 2.0F), stroke);

    if (!title.empty()) {
        const float tw = font.measureText(title.data(), title.size(), SkTextEncoding::kUTF8);
        const SkRect mask = SkRect::MakeXYWH(rect.left() + 8.0F, rect.top(),
                                             std::min(rect.width() - 16.0F, tw + 8.0F), 14.0F);
        SkPaint bg;
        bg.setColor(ToSkColor(palette.bg_surface));
        canvas->drawRect(mask, bg);
        DrawTextBox(canvas, title, font, palette.text_primary,
                    SkRect::MakeXYWH(mask.left() + 4.0F, mask.top(), mask.width() - 4.0F, 14.0F),
                    TextAlign::Left, true);
    }
}

void DrawClassicTabButton(SkCanvas* canvas, SkRect rect, std::string_view label, IconId icon,
                          ColorRgba icon_color, const SkFont& font, const ThemePalette& palette,
                          bool active, bool hovered, bool bottom_attached) {
    if (canvas == nullptr || rect.width() <= 4.0F) {
        return;
    }
    const ColorRgba bg =
        active ? palette.bg_surface : (hovered ? palette.bg_elevated : palette.bg_canvas);
    const SkRect fill_rect =
        active ? (bottom_attached ? SkRect::MakeLTRB(rect.left() + 0.5F, rect.top() - 1.0F,
                                                     rect.right() - 0.5F, rect.bottom())
                                  : SkRect::MakeLTRB(rect.left() + 0.5F, rect.top(),
                                                     rect.right() - 0.5F, rect.bottom() + 1.0F))
               : rect;
    SkPaint fill;
    fill.setColor(ToSkColor(bg));
    canvas->drawRect(fill_rect, fill);

    SkPaint border;
    border.setColor(ToSkColor(palette.border_strong));
    border.setStrokeWidth(1.0F);
    const float edge_top = (bottom_attached && active) ? (rect.top() - 1.0F) : rect.top();
    canvas->drawLine(rect.left(), edge_top, rect.left(), rect.bottom(), border);
    canvas->drawLine(rect.right(), edge_top, rect.right(), rect.bottom(), border);
    if (bottom_attached) {
        canvas->drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom(), border);
        if (!active) {
            canvas->drawLine(rect.left(), rect.top(), rect.right(), rect.top(), border);
        }
    } else {
        canvas->drawLine(rect.left(), rect.top(), rect.right(), rect.top(), border);
        if (!active) {
            canvas->drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom(), border);
        }
    }

    const float icon_sz = 14.0F;
    const float ix = rect.left() + 8.0F;
    const float iy = rect.centerY() - icon_sz * 0.5F;
    DrawIcon(canvas, icon, SkRect::MakeXYWH(ix, iy, icon_sz, icon_sz), icon_color, 1.5F);
    const SkRect text_r =
        SkRect::MakeLTRB(ix + icon_sz + 5.0F, rect.top(), rect.right() - 6.0F, rect.bottom());
    DrawTextBox(canvas, label, font, active ? palette.text_primary : palette.text_secondary, text_r,
                TextAlign::Left, true);
}

void DrawTooltip(SkCanvas* canvas, SkRect anchor_rect, float window_w, float window_h,
                 std::string_view text, const SkFont& font, const ThemePalette& palette,
                 float opacity) {
    const float alpha = std::clamp(opacity, 0.0F, 1.0F);
    if (canvas == nullptr || text.empty() || alpha <= 0.01F) {
        return;
    }
    const std::uint8_t alpha_u8 = static_cast<std::uint8_t>(alpha * 255.0F);
    const float max_tip_w = std::min(460.0F, std::max(80.0F, window_w - 16.0F));
    const float max_text_w = std::max(40.0F, max_tip_w - 18.0F);
    const float text_w = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);

    std::string line1;
    std::string line2;
    if (text_w <= max_text_w) {
        line1 = std::string(text);
    } else {
        std::size_t split = text.size();
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == ' ' || text[i] == ',') {
                const std::size_t end = (text[i] == ',') ? i + 1U : i;
                if (font.measureText(text.data(), end, SkTextEncoding::kUTF8) <= max_text_w) {
                    split = end;
                } else {
                    break;
                }
            }
        }
        if (split < text.size()) {
            line1 = std::string(text.substr(0, split));
            line2 = std::string(text.substr(split));
            while (!line2.empty() && line2.front() == ' ') {
                line2.erase(line2.begin());
            }
        } else {
            line1 = std::string(text);
        }
    }

    const float w1 = font.measureText(line1.data(), line1.size(), SkTextEncoding::kUTF8);
    const float w2 =
        line2.empty() ? 0.0F : font.measureText(line2.data(), line2.size(), SkTextEncoding::kUTF8);
    const float tip_w = std::min(max_tip_w, std::max(w1, w2) + 18.0F);
    const float tip_h = line2.empty() ? 24.0F : 40.0F;
    const float raw_x = anchor_rect.centerX() - tip_w * 0.5F;
    const float x = std::clamp(raw_x, 8.0F, std::max(8.0F, window_w - tip_w - 8.0F));
    float y = anchor_rect.bottom() + 6.0F;
    if (y + tip_h > window_h - 6.0F) {
        const float above_y = anchor_rect.top() - tip_h - 6.0F;
        y = (above_y >= 6.0F) ? above_y : std::max(6.0F, window_h - tip_h - 6.0F);
    }
    const SkRect tip_rect = SkRect::MakeXYWH(x, y, tip_w, tip_h);
    const SkRRect rrect = SkRRect::MakeRectXY(tip_rect, 2.0F, 2.0F);

    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_elevated, alpha_u8));
    canvas->drawRRect(rrect, bg);

    SkRect border_rect = tip_rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(palette.border_strong, alpha_u8));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), stroke);

    ColorRgba fg = palette.text_primary;
    fg.a = static_cast<std::uint8_t>((static_cast<unsigned>(fg.a) * alpha_u8) / 255U);
    if (line2.empty()) {
        DrawTextBox(canvas, line1, font, fg,
                    SkRect::MakeLTRB(tip_rect.left() + 6.0F, tip_rect.top(),
                                     tip_rect.right() - 6.0F, tip_rect.bottom()),
                    TextAlign::Center, true);
    } else {
        DrawTextBox(canvas, line1, font, fg,
                    SkRect::MakeXYWH(tip_rect.left() + 8.0F, tip_rect.top() + 3.0F,
                                     tip_rect.width() - 16.0F, 17.0F),
                    TextAlign::Left, true);
        DrawTextBox(canvas, line2, font, fg,
                    SkRect::MakeXYWH(tip_rect.left() + 8.0F, tip_rect.top() + 20.0F,
                                     tip_rect.width() - 16.0F, 17.0F),
                    TextAlign::Left, true);
    }
}

void DrawDropdownTrigger(SkCanvas* canvas, SkRect rect, std::string_view selected_label,
                         const SkFont& font, const ThemePalette& palette, bool hovered, bool open,
                         bool enabled) {
    if (canvas == nullptr || rect.width() <= 8.0F) {
        return;
    }
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint fill;
    fill.setColor(ToSkColor(!enabled
                                ? palette.bg_surface
                                : ((hovered || open) ? palette.bg_elevated : palette.bg_canvas)));
    canvas->drawRRect(rrect, fill);

    SkRect br = rect;
    br.inset(0.5F, 0.5F);
    SkPaint border;
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(
        ToSkColor(open ? palette.accent_primary
                       : (hovered && enabled ? palette.border_strong : palette.border_subtle)));
    canvas->drawRRect(SkRRect::MakeRectXY(br, 2.0F, 2.0F), border);

    const ColorRgba fg = enabled ? palette.text_primary : palette.text_muted;
    const SkRect text_r =
        SkRect::MakeLTRB(rect.left() + 8.0F, rect.top(), rect.right() - 22.0F, rect.bottom());
    DrawTextBox(canvas, selected_label, font, fg, text_r, TextAlign::Left, true);

    const SkRect chev_r =
        SkRect::MakeXYWH(rect.right() - 18.0F, rect.centerY() - 6.0F, 12.0F, 12.0F);
    DrawIcon(canvas, open ? IconId::ChevronUp : IconId::ChevronDown, chev_r, palette.text_secondary,
             1.6F);
}

void DrawDropdownPopup(SkCanvas* canvas, const DropdownState& state, float mouse_x, float mouse_y,
                       const SkFont& font, const ThemePalette& palette, int highlighted_index) {
    if (canvas == nullptr || !state.open || state.options.empty()) {
        return;
    }
    const SkRect popup = ToSkRect(state.popup_rect);
    const SkRRect frame = SkRRect::MakeRectXY(popup, 2.0F, 2.0F);

    SkRect shadow_r = popup;
    shadow_r.offset(0.0F, 2.0F);
    SkPaint shadow;
    shadow.setColor(ToSkColor(palette.shadow_scrim));
    canvas->drawRRect(SkRRect::MakeRectXY(shadow_r, 2.0F, 2.0F), shadow);

    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRRect(frame, bg);

    canvas->save();
    canvas->clipRRect(frame, true);
    for (std::size_t i = 0; i < state.options.size() && i < state.item_rects.size(); ++i) {
        const SkRect ir = ToSkRect(state.item_rects[i]);
        if (ir.bottom() < popup.top() || ir.top() > popup.bottom()) {
            continue;
        }
        const bool hovered =
            ir.contains(mouse_x, mouse_y) ||
            (highlighted_index >= 0 && static_cast<std::size_t>(highlighted_index) == i);
        const bool selected = (i == state.selected_index);
        if (hovered) {
            SkPaint hbg;
            hbg.setColor(ToSkColor(palette.bg_selected));
            canvas->drawRect(ir, hbg);
        } else if (selected) {
            SkPaint sbg;
            sbg.setColor(ToSkColor(palette.bg_surface));
            canvas->drawRect(ir, sbg);
        }
        const ColorRgba fg = hovered ? palette.text_on_accent
                                     : (selected ? palette.text_accent : palette.text_primary);
        DrawTextBox(canvas, state.options[i], font, fg,
                    SkRect::MakeLTRB(ir.left() + 8.0F, ir.top(), ir.right() - 8.0F, ir.bottom()),
                    TextAlign::Left, true);
    }
    canvas->restore();

    SkRect br = popup;
    br.inset(0.5F, 0.5F);
    SkPaint border;
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_strong));
    canvas->drawRRect(SkRRect::MakeRectXY(br, 2.0F, 2.0F), border);
}

SkRect TextInputInnerRect(SkRect rect, const TextInputState& input, bool leading_search_icon,
                          bool enabled) noexcept {
    SkRect inner = rect;
    inner.inset(8.0F, 2.0F);
    if (leading_search_icon) {
        inner = SkRect::MakeLTRB(inner.left() + 20.0F, inner.top(), inner.right(), inner.bottom());
    }
    if (leading_search_icon && enabled && !input.text.empty()) {
        inner = SkRect::MakeLTRB(inner.left(), inner.top(),
                                 std::max(inner.left(), inner.right() - 20.0F), inner.bottom());
    }
    return inner;
}

std::size_t HitTestTextInputByte(std::string_view text, const SkFont& font,
                                 float local_x) noexcept {
    if (text.empty() || local_x <= 0.0F) {
        return 0U;
    }
    std::vector<std::size_t> stops;
    stops.reserve(text.size() + 1U);
    stops.push_back(0U);
    for (std::size_t i = 0U; i < text.size(); ++i) {
        const auto b = static_cast<unsigned char>(text[i]);
        if (i > 0U && (b & 0xC0U) != 0x80U) {
            stops.push_back(i);
        }
    }
    stops.push_back(text.size());

    std::size_t lo = 0U;
    std::size_t hi = stops.size() - 1U;
    while (lo + 1U < hi) {
        const std::size_t mid = lo + (hi - lo) / 2U;
        const float w = font.measureText(text.data(), stops[mid], SkTextEncoding::kUTF8);
        if (w <= local_x) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    const float w_lo = font.measureText(text.data(), stops[lo], SkTextEncoding::kUTF8);
    const float w_hi = font.measureText(text.data(), stops[hi], SkTextEncoding::kUTF8);
    return (local_x - w_lo <= w_hi - local_x) ? stops[lo] : stops[hi];
}

bool HandleTextInputMouseDown(TextInputState& input, SkRect rect, const SkFont& font, float x,
                              float y, bool leading_search_icon, bool enabled,
                              bool shift) noexcept {
    if (!enabled || !rect.contains(x, y)) {
        return false;
    }
    const SkRect inner = TextInputInnerRect(rect, input, leading_search_icon, enabled);
    const std::uint8_t streak = input.RegisterClick(x, y);
    const float local_x = std::max(0.0F, x - inner.left() + input.scroll_x);
    const std::size_t byte_pos = HitTestTextInputByte(input.text, font, local_x);

    if (streak >= 3U) {
        input.Focus(true);
    } else if (streak == 2U) {
        input.Focus(false);
        input.SelectWordAt(byte_pos);
    } else if (shift && input.focused) {
        input.cursor = byte_pos;
    } else {
        input.Focus(false);
        input.cursor = byte_pos;
        input.anchor = byte_pos;
    }
    input.mouse_selecting = true;
    const float cur_w = font.measureText(
        input.text.data(), std::min(input.cursor, input.text.size()), SkTextEncoding::kUTF8);
    input.EnsureCursorVisible(cur_w, inner.width(), 6.0F);
    return true;
}

bool HandleTextInputMouseMove(TextInputState& input, SkRect rect, const SkFont& font, float x,
                              bool leading_search_icon, bool enabled) noexcept {
    if (!enabled || !input.mouse_selecting) {
        return false;
    }
    const SkRect inner = TextInputInnerRect(rect, input, leading_search_icon, enabled);
    if (x < inner.left()) {
        input.scroll_x = std::max(0.0F, input.scroll_x - std::min(24.0F, inner.left() - x));
    } else if (x > inner.right()) {
        const float full_w =
            font.measureText(input.text.data(), input.text.size(), SkTextEncoding::kUTF8);
        const float max_scroll = std::max(0.0F, full_w - inner.width() + 6.0F);
        input.scroll_x = std::min(max_scroll, input.scroll_x + std::min(24.0F, x - inner.right()));
    }
    const float local_x = std::max(0.0F, x - inner.left() + input.scroll_x);
    input.cursor = HitTestTextInputByte(input.text, font, local_x);
    const float cur_w = font.measureText(
        input.text.data(), std::min(input.cursor, input.text.size()), SkTextEncoding::kUTF8);
    input.EnsureCursorVisible(cur_w, inner.width(), 6.0F);
    return true;
}

void DrawSearchInput(SkCanvas* canvas, SkRect rect, TextInputState& input, const SkFont& font,
                     const ThemePalette& palette, bool show_cursor, bool leading_search_icon,
                     bool enabled, bool clear_hovered) {
    if (canvas == nullptr) {
        return;
    }
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(ToSkColor(enabled ? palette.bg_canvas : palette.bg_surface));
    canvas->drawRRect(rrect, fill);

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    const SkRRect border_rrect = SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    const ColorRgba border_col = (enabled && input.focused)
                                     ? palette.accent_primary
                                     : (enabled ? palette.border_strong : palette.border_subtle);
    stroke.setColor(ToSkColor(border_col, enabled ? 255 : 160));
    canvas->drawRRect(border_rrect, stroke);

    if (leading_search_icon) {
        const SkRect icon_box =
            SkRect::MakeXYWH(rect.left() + 8.0F, rect.centerY() - 7.0F, 14.0F, 14.0F);
        DrawIcon(canvas, IconId::Search, icon_box,
                 input.focused ? palette.text_secondary : palette.text_muted, 1.5F);
    }

    const SkRect inner = TextInputInnerRect(rect, input, leading_search_icon, enabled);
    const bool show_clear = leading_search_icon && enabled && !input.text.empty();
    canvas->save();
    canvas->clipRect(inner);

    const float base_y = BaselineY(font, inner);
    if (input.text.empty()) {
        input.scroll_x = 0.0F;
        DrawTextBox(canvas, input.placeholder, font, palette.text_muted, inner, TextAlign::Left,
                    true);
    } else {
        const auto [sel_lo, sel_hi] = input.SelectionRange();
        const float prefix_w = font.measureText(input.text.data(), sel_lo, SkTextEncoding::kUTF8);
        const float sel_end_w = font.measureText(input.text.data(), sel_hi, SkTextEncoding::kUTF8);
        if (input.focused && enabled) {
            const float cursor_w =
                font.measureText(input.text.data(), std::min(input.cursor, input.text.size()),
                                 SkTextEncoding::kUTF8);
            input.EnsureCursorVisible(cursor_w, inner.width(), 6.0F);
        } else {
            input.scroll_x = 0.0F;
        }
        const float draw_x = inner.x() - input.scroll_x;

        if (sel_lo != sel_hi && input.focused && enabled) {
            const SkRect sel_rect = SkRect::MakeLTRB(draw_x + prefix_w, inner.top() + 3.0F,
                                                     draw_x + sel_end_w, inner.bottom() - 3.0F);
            SkPaint sel_paint;
            sel_paint.setColor(ToSkColor(palette.bg_selected));
            canvas->drawRect(sel_rect, sel_paint);

            SkPaint text_paint;
            text_paint.setAntiAlias(true);
            text_paint.setColor(ToSkColor(palette.text_primary));
            canvas->save();
            canvas->clipRect(sel_rect, SkClipOp::kDifference);
            canvas->drawSimpleText(input.text.data(), input.text.size(), SkTextEncoding::kUTF8,
                                   draw_x, base_y, font, text_paint);
            canvas->restore();

            text_paint.setColor(ToSkColor(palette.text_on_accent));
            canvas->save();
            canvas->clipRect(sel_rect);
            canvas->drawSimpleText(input.text.data(), input.text.size(), SkTextEncoding::kUTF8,
                                   draw_x, base_y, font, text_paint);
            canvas->restore();
        } else {
            SkPaint text_paint;
            text_paint.setAntiAlias(true);
            text_paint.setColor(ToSkColor(enabled ? palette.text_primary : palette.text_muted));
            canvas->drawSimpleText(input.text.data(), input.text.size(), SkTextEncoding::kUTF8,
                                   draw_x, base_y, font, text_paint);
        }
    }

    if (enabled && input.focused && show_cursor) {
        const std::size_t safe_cur = std::min(input.cursor, input.text.size());
        const float cursor_w = font.measureText(input.text.data(), safe_cur, SkTextEncoding::kUTF8);
        const float cx = inner.x() + cursor_w - input.scroll_x;
        SkPaint cur_paint;
        cur_paint.setColor(ToSkColor(palette.accent_primary));
        cur_paint.setStrokeWidth(1.5F);
        canvas->drawLine(cx, inner.top() + 4.0F, cx, inner.bottom() - 4.0F, cur_paint);
    }
    canvas->restore();

    if (show_clear) {
        const SkRect clr = SearchInputClearRect(rect);
        if (clear_hovered) {
            SkPaint hbg;
            hbg.setAntiAlias(true);
            hbg.setColor(ToSkColor(palette.bg_elevated));
            canvas->drawRRect(SkRRect::MakeRectXY(clr, 2.0F, 2.0F), hbg);
        }
        SkPaint x_paint;
        x_paint.setAntiAlias(true);
        x_paint.setStyle(SkPaint::kStroke_Style);
        x_paint.setStrokeWidth(1.5F);
        x_paint.setStrokeCap(SkPaint::kRound_Cap);
        x_paint.setColor(ToSkColor(clear_hovered ? palette.text_primary : palette.text_muted));
        const float cx = clr.centerX();
        const float cy = clr.centerY();
        canvas->drawLine(cx - 3.5F, cy - 3.5F, cx + 3.5F, cy + 3.5F, x_paint);
        canvas->drawLine(cx + 3.5F, cy - 3.5F, cx - 3.5F, cy + 3.5F, x_paint);
    }
}

float DrawKeycap(SkCanvas* canvas, float x, float y, std::string_view label, const SkFont& font,
                 const ThemePalette& palette) {
    if (canvas == nullptr || label.empty()) {
        return 0.0F;
    }
    const float tw = font.measureText(label.data(), label.size(), SkTextEncoding::kUTF8);
    const float w = std::ceil(tw) + 12.0F;
    constexpr float kH = 20.0F;
    const SkRect rect = SkRect::MakeXYWH(x, y, w, kH);
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 4.0F, 4.0F);

    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRRect(rrect, fill);

    SkRect br = rect;
    br.inset(0.5F, 0.5F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(palette.border_strong));
    canvas->drawRRect(SkRRect::MakeRectXY(br, 3.5F, 3.5F), stroke);

    DrawTextBox(canvas, label, font, palette.text_secondary, rect, TextAlign::Center, false);
    return w;
}

void DrawDialogFooter(SkCanvas* canvas, SkRect content, float footer_y,
                      const ThemePalette& palette) {
    if (canvas == nullptr) {
        return;
    }
    SkPaint sep;
    sep.setColor(ToSkColor(palette.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(content.left() - 20.0F, footer_y, content.right() + 20.0F, footer_y, sep);
}

void DrawClassicDialogFooter(SkCanvas* canvas, float win_w, float win_h,
                             const ThemePalette& palette, std::string_view error_text,
                             const SkFont* error_font, float error_max_x) {
    if (canvas == nullptr) {
        return;
    }
    const float top = std::max(0.0F, win_h - DialogMetrics::kFooterH);
    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_sidebar));
    canvas->drawRect(SkRect::MakeLTRB(0.0F, top, win_w, win_h), bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(0.0F, top + 0.5F, win_w, top + 0.5F, sep);

    if (!error_text.empty() && error_font != nullptr) {
        const float max_x = (error_max_x > DialogMetrics::kMargin + 16.0F)
                                ? error_max_x
                                : std::max(DialogMetrics::kMargin + 16.0F, win_w - 200.0F);
        DrawTextBox(canvas, error_text, *error_font, palette.status_error,
                    SkRect::MakeLTRB(DialogMetrics::kMargin, top, max_x, win_h), TextAlign::Left,
                    true);
    }
}

void DrawInsetListFrame(SkCanvas* canvas, SkRect rect, const ThemePalette& palette) {
    if (canvas == nullptr || rect.width() <= 2.0F || rect.height() <= 2.0F) {
        return;
    }
    const SkRRect frame = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_strong));
    canvas->drawRRect(SkRRect::MakeRectXY(rect.makeInset(0.5F, 0.5F), 2.0F, 2.0F), border);
}

void DrawTabBar(SkCanvas* canvas, SkRect rect, std::span<const std::string_view> labels,
                std::size_t active_tab, std::optional<std::size_t> hovered_tab, const SkFont& font,
                const ThemePalette& palette, std::optional<float> active_indicator_x,
                std::span<const float> hover_alphas) {
    if (canvas == nullptr || labels.empty()) {
        return;
    }
    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_surface));
    canvas->drawRect(rect, bg);

    SkPaint border;
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawLine(rect.left(), rect.bottom() - 1.0F, rect.right(), rect.bottom() - 1.0F, border);

    constexpr float kPadLeft = 12.0F;
    const float usable_w = std::max(0.0F, rect.width() - kPadLeft * 2.0F);
    const float tab_w = std::min(100.0F, usable_w / static_cast<float>(labels.size()));
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const SkRect tab_rect = SkRect::MakeXYWH(
            rect.x() + kPadLeft + static_cast<float>(i) * tab_w, rect.y(), tab_w, rect.height());
        const bool is_active = (i == active_tab);
        const bool is_hover = hovered_tab.has_value() && *hovered_tab == i;
        const float hover_t = (i < hover_alphas.size()) ? std::clamp(hover_alphas[i], 0.0F, 1.0F)
                                                        : (is_hover ? 1.0F : 0.0F);
        if (!is_active && hover_t > 0.01F) {
            SkRect pill = tab_rect;
            pill.inset(4.0F, 4.0F);
            SkPaint hover_bg;
            hover_bg.setAntiAlias(true);
            hover_bg.setColor(
                ToSkColor(palette.bg_elevated, static_cast<std::uint8_t>(hover_t * 255.0F)));
            canvas->drawRRect(SkRRect::MakeRectXY(pill, 5.0F, 5.0F), hover_bg);
        }
        const ColorRgba text_color =
            is_active ? palette.text_primary
                      : LerpColor(palette.text_secondary, palette.text_primary, hover_t);
        DrawTextBox(canvas, labels[i], font, text_color, tab_rect, TextAlign::Center, true);
    }

    if (active_tab < labels.size()) {
        const float ind_w = std::max(16.0F, tab_w - 28.0F);
        const float ind_x = active_indicator_x.has_value()
                                ? *active_indicator_x
                                : TabBarActiveIndicatorX(rect, labels.size(), active_tab);
        SkPaint indicator;
        indicator.setAntiAlias(true);
        indicator.setColor(ToSkColor(palette.accent_primary));
        canvas->drawRRect(
            SkRRect::MakeRectXY(SkRect::MakeXYWH(ind_x, rect.bottom() - 2.0F, ind_w, 2.0F), 1.0F,
                                1.0F),
            indicator);
    }
}

float TabBarActiveIndicatorX(SkRect rect, std::size_t tab_count, std::size_t active_tab) noexcept {
    if (tab_count == 0U) {
        return rect.left();
    }
    constexpr float kPadLeft = 12.0F;
    const float usable_w = std::max(0.0F, rect.width() - kPadLeft * 2.0F);
    const float tab_w = std::min(100.0F, usable_w / static_cast<float>(tab_count));
    const float ind_w = std::max(16.0F, tab_w - 28.0F);
    const float tab_center_x =
        rect.x() + kPadLeft + (static_cast<float>(active_tab) + 0.5F) * tab_w;
    return tab_center_x - ind_w * 0.5F;
}

std::optional<std::size_t> HitTestTabBar(SkRect rect, std::size_t tab_count, float x,
                                         float y) noexcept {
    if (tab_count == 0U || !rect.contains(x, y)) {
        return std::nullopt;
    }
    constexpr float kPadLeft = 12.0F;
    const float usable_w = std::max(0.0F, rect.width() - kPadLeft * 2.0F);
    const float tab_w = std::min(100.0F, usable_w / static_cast<float>(tab_count));
    if (tab_w <= 0.0F || x < rect.left() + kPadLeft) {
        return std::nullopt;
    }
    const auto idx = static_cast<std::size_t>((x - (rect.left() + kPadLeft)) / tab_w);
    if (idx < tab_count) {
        return idx;
    }
    return std::nullopt;
}

void DrawCheckbox(SkCanvas* canvas, SkRect rect, bool checked, std::string_view label,
                  const SkFont& font, const ThemePalette& palette, float check_t,
                  bool indeterminate, bool on_selected) {
    if (canvas == nullptr) {
        return;
    }
    const float t = indeterminate ? 1.0F
                                  : (check_t >= 0.0F ? std::clamp(check_t, 0.0F, 1.0F)
                                                     : (checked ? 1.0F : 0.0F));
    const float box_size = 14.0F;
    const float box_y = rect.y() + (rect.height() - box_size) * 0.5F;
    const SkRect box = SkRect::MakeXYWH(rect.x(), box_y, box_size, box_size);
    const SkRRect rbox = SkRRect::MakeRectXY(box, 2.0F, 2.0F);

    const ColorRgba fill_on = on_selected ? palette.text_on_accent : palette.accent_primary;
    const ColorRgba fill_off = on_selected ? palette.bg_selected : palette.bg_canvas;
    const ColorRgba tick_col = on_selected ? palette.bg_selected : palette.text_on_accent;
    const ColorRgba border_off = on_selected ? palette.text_on_accent : palette.border_strong;

    SkPaint box_paint;
    box_paint.setAntiAlias(true);
    box_paint.setColor(ToSkColor(LerpColor(fill_off, fill_on, t)));
    canvas->drawRRect(rbox, box_paint);

    if (t < 0.99F) {
        SkRect br = box;
        br.inset(0.5F, 0.5F);
        SkPaint border_paint;
        border_paint.setAntiAlias(true);
        border_paint.setStyle(SkPaint::kStroke_Style);
        border_paint.setStrokeWidth(1.0F);
        border_paint.setColor(ToSkColor(LerpColor(border_off, fill_on, t)));
        canvas->drawRRect(SkRRect::MakeRectXY(br, 2.0F, 2.0F), border_paint);
    }

    if (indeterminate) {
        SkPaint dash;
        dash.setAntiAlias(true);
        dash.setColor(ToSkColor(tick_col));
        canvas->drawRect(
            SkRect::MakeXYWH(box.left() + 3.0F, box.centerY() - 1.0F, box.width() - 6.0F, 2.0F),
            dash);
    } else if (t > 0.01F) {
        SkPathBuilder pb;
        pb.moveTo(box.left() + 3.0F, box.centerY() + 0.5F);
        pb.lineTo(box.left() + 5.8F, box.bottom() - 3.5F);
        pb.lineTo(box.right() - 3.0F, box.top() + 3.5F);
        const SkPath check = pb.detach();

        SkPaint tick;
        tick.setAntiAlias(true);
        tick.setStyle(SkPaint::kStroke_Style);
        tick.setStrokeWidth(1.5F);
        tick.setStrokeCap(SkPaint::kRound_Cap);
        tick.setStrokeJoin(SkPaint::kRound_Join);
        tick.setColor(ToSkColor(tick_col, static_cast<std::uint8_t>(t * 255.0F)));
        canvas->drawPath(check, tick);
    }

    if (!label.empty()) {
        const SkRect text_rect =
            SkRect::MakeLTRB(box.right() + 7.0F, rect.top(), rect.right(), rect.bottom());
        DrawTextBox(canvas, label, font,
                    on_selected ? palette.text_on_accent : palette.text_primary, text_rect,
                    TextAlign::Left, true);
    }
}

void DrawProgressBar(SkCanvas* canvas, SkRect rect, double progress, ColorRgba fill_color,
                     const SkFont& font, const ThemePalette& palette, bool show_label) {
    if (canvas == nullptr || rect.width() <= 8.0F) {
        return;
    }
    const double clamped = std::clamp(progress, 0.0, 1.0);
    const float bar_h = std::min(16.0F, std::max(10.0F, rect.height() - 6.0F));
    const SkRect bar =
        SkRect::MakeXYWH(rect.x(), rect.centerY() - bar_h * 0.5F, rect.width(), bar_h);

    SkPaint track;
    track.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(bar, track);

    const float fill_w = bar.width() * static_cast<float>(clamped);
    const SkRect filled_rect = SkRect::MakeXYWH(bar.x(), bar.y(), fill_w, bar.height());
    if (clamped > 0.001) {
        SkPaint fill;
        fill.setColor(ToSkColor(fill_color));
        canvas->drawRect(filled_rect, fill);
    }

    SkRect border_r = bar;
    border_r.inset(0.5F, 0.5F);
    SkPaint border;
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_strong));
    canvas->drawRect(border_r, border);

    if (show_label && bar.width() >= 36.0F) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.1f%%", clamped * 100.0);
        if (fill_w <= 1.0F) {
            DrawTextBox(canvas, buf, font, palette.text_primary, bar, TextAlign::Center, false);
        } else if (fill_w >= bar.width() - 1.0F) {
            DrawTextBox(canvas, buf, font, palette.text_on_accent, bar, TextAlign::Center, false);
        } else {
            canvas->save();
            canvas->clipRect(
                SkRect::MakeLTRB(filled_rect.right(), bar.top(), bar.right(), bar.bottom()));
            DrawTextBox(canvas, buf, font, palette.text_primary, bar, TextAlign::Center, false);
            canvas->restore();

            canvas->save();
            canvas->clipRect(filled_rect);
            DrawTextBox(canvas, buf, font, palette.text_on_accent, bar, TextAlign::Center, false);
            canvas->restore();
        }
    }
}

void DrawSplitHandle(SkCanvas* canvas, SkRect rect, bool hovered_or_dragging,
                     const ThemePalette& palette) {
    if (canvas == nullptr) {
        return;
    }
    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(rect, bg);

    SkPaint line;
    line.setColor(ToSkColor(hovered_or_dragging ? palette.text_secondary : palette.border_subtle,
                            hovered_or_dragging ? 160 : 255));
    const float h = hovered_or_dragging ? 2.0F : 1.0F;
    const float cy = rect.centerY() - h * 0.5F;
    canvas->drawRect(SkRect::MakeXYWH(rect.left(), cy, rect.width(), h), line);
}

void DrawScrollbar(SkCanvas* canvas, SkRect container_rect, const ScrollState& scroll,
                   float mouse_x, float mouse_y, const ThemePalette& palette) {
    if (canvas == nullptr || scroll.MaxScroll() <= 0.0F) {
        return;
    }
    const UiRect track =
        ScrollState::ScrollbarTrackRect(UiRect{container_rect.left(), container_rect.top(),
                                               container_rect.width(), container_rect.height()});
    const UiRect thumb = scroll.ScrollbarThumbRect(track);
    if (thumb.w <= 0.0F || thumb.h <= 0.0F) {
        return;
    }
    const bool track_hovered = track.Contains(mouse_x, mouse_y);
    const bool thumb_hovered = thumb.Contains(mouse_x, mouse_y);
    const bool active_track = track_hovered || scroll.scrollbar_dragging;

    if (active_track) {
        SkPaint track_paint;
        track_paint.setAntiAlias(true);
        track_paint.setColor(ToSkColor(palette.bg_elevated, 140));
        canvas->drawRRect(SkRRect::MakeRectXY(ToSkRect(track), 4.0F, 4.0F), track_paint);
    }

    const float pill_w = active_track ? 8.0F : 5.0F;
    const float pill_r = pill_w * 0.5F;
    const float pill_x = thumb.x + (thumb.w - pill_w) - (active_track ? 1.0F : 0.5F);
    const SkRect pill_rect = SkRect::MakeXYWH(pill_x, thumb.y, pill_w, thumb.h);

    const ColorRgba thumb_col = scroll.scrollbar_dragging
                                    ? palette.accent_primary
                                    : (thumb_hovered ? palette.text_secondary : palette.text_muted);
    SkPaint thumb_paint;
    thumb_paint.setAntiAlias(true);
    thumb_paint.setColor(
        ToSkColor(thumb_col, scroll.scrollbar_dragging || thumb_hovered ? 255 : 190));
    canvas->drawRRect(SkRRect::MakeRectXY(pill_rect, pill_r, pill_r), thumb_paint);
}

void LayoutContextMenu(std::vector<ContextMenuItem>& items, SkRect& out_menu_rect, float anchor_x,
                       float anchor_y, float viewport_w, float viewport_h, const SkFont& font,
                       float min_width, float* out_content_h) {
    constexpr float kPadY = 3.0F;
    constexpr float kItemH = 24.0F;
    constexpr float kSepH = 7.0F;
    constexpr float kLeftGutter = 32.0F;
    constexpr float kRightPad = 14.0F;

    float max_label_w = 0.0F;
    float total_h = kPadY * 2.0F;
    for (const auto& item : items) {
        if (item.is_separator) {
            total_h += kSepH;
        } else {
            total_h += kItemH;
            const float w =
                font.measureText(item.label.data(), item.label.size(), SkTextEncoding::kUTF8);
            max_label_w = std::max(max_label_w, w);
        }
    }
    if (out_content_h != nullptr) {
        *out_content_h = total_h;
    }

    const float max_w = std::max(80.0F, viewport_w - 8.0F);
    const float menu_w =
        std::min(max_w, std::max(min_width, std::ceil(kLeftGutter + max_label_w + kRightPad)));
    const float max_h = std::max(40.0F, viewport_h - 12.0F);
    const float clamped_h = std::min(total_h, max_h);
    const float mx = std::max(4.0F, std::min(anchor_x, viewport_w - menu_w - 4.0F));
    const float my = std::max(4.0F, std::min(anchor_y, viewport_h - clamped_h - 4.0F));
    out_menu_rect = SkRect::MakeXYWH(mx, my, menu_w, clamped_h);

    float y = my + kPadY;
    for (auto& item : items) {
        if (item.is_separator) {
            item.rect = SkRect::MakeXYWH(mx, y, menu_w, kSepH);
            y += kSepH;
        } else {
            item.rect = SkRect::MakeXYWH(mx + 4.0F, y, menu_w - 8.0F, kItemH);
            y += kItemH;
        }
    }
}

void DrawContextMenu(SkCanvas* canvas, SkRect menu_rect, std::span<const ContextMenuItem> items,
                     float mouse_x, float mouse_y, const SkFont& font, const ThemePalette& palette,
                     float reveal_t, float scroll_y, float content_h, int highlighted_index) {
    const float alpha = std::clamp(reveal_t, 0.0F, 1.0F);
    if (canvas == nullptr || items.empty() || alpha <= 0.01F) {
        return;
    }

    const bool use_layer = alpha < 0.99F;
    if (use_layer) {
        SkRect layer_bounds = menu_rect;
        layer_bounds.outset(6.0F, 8.0F);
        canvas->saveLayerAlpha(&layer_bounds, static_cast<std::uint8_t>(alpha * 255.0F));
    }
    const float dy = -(1.0F - alpha) * 3.0F;
    canvas->save();
    canvas->translate(0.0F, dy);

    SkPaint shadow;
    shadow.setAntiAlias(true);
    shadow.setColor(ToSkColor(palette.shadow_scrim));
    SkRect shadow_rect = menu_rect;
    shadow_rect.offset(1.0F, 2.0F);
    canvas->drawRRect(SkRRect::MakeRectXY(shadow_rect, 2.0F, 2.0F), shadow);

    const SkRRect frame = SkRRect::MakeRectXY(menu_rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_surface));
    canvas->drawRRect(frame, bg);

    canvas->save();
    canvas->clipRRect(frame, true);
    const float eff_scroll = std::max(0.0F, scroll_y);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        SkRect ir = item.rect;
        ir.offset(0.0F, -eff_scroll);
        if (ir.bottom() < menu_rect.top() || ir.top() > menu_rect.bottom()) {
            continue;
        }
        if (item.is_separator) {
            SkPaint sep;
            sep.setColor(ToSkColor(palette.border_subtle));
            const float sy = ir.centerY();
            canvas->drawLine(ir.left() + 6.0F, sy, ir.right() - 6.0F, sy, sep);
            continue;
        }

        const bool kbd_hl =
            (highlighted_index >= 0 && static_cast<std::size_t>(highlighted_index) == i);
        const bool hovered =
            item.enabled &&
            ((menu_rect.contains(mouse_x, mouse_y) && ir.contains(mouse_x, mouse_y)) || kbd_hl);
        if (hovered) {
            SkPaint hover;
            hover.setAntiAlias(true);
            hover.setColor(item.destructive ? ToSkColor(palette.bg_destructive)
                                            : ToSkColor(palette.bg_selected));
            canvas->drawRRect(SkRRect::MakeRectXY(ir, 2.0F, 2.0F), hover);
        }

        if (item.checkable) {
            const SkRect check_rect =
                SkRect::MakeXYWH(ir.left() + 8.0F, ir.top(), ir.width() - 16.0F, ir.height());
            DrawCheckbox(canvas, check_rect, item.checked, item.label, font, palette,
                         item.check_anim.current, false, hovered);
            continue;
        }

        if (item.icon.has_value()) {
            const ColorRgba icon_color =
                !item.enabled
                    ? palette.text_muted
                    : (hovered
                           ? palette.text_on_accent
                           : (item.destructive ? palette.status_error : palette.text_secondary));
            const SkRect icon_box =
                SkRect::MakeXYWH(ir.left() + 8.0F, ir.centerY() - 7.0F, 14.0F, 14.0F);
            DrawIcon(canvas, *item.icon, icon_box, icon_color, 1.5F);
        }

        const SkRect text_r =
            SkRect::MakeLTRB(ir.left() + 30.0F, ir.top(), ir.right() - 10.0F, ir.bottom());
        const ColorRgba label_color =
            !item.enabled
                ? palette.text_muted
                : (hovered ? palette.text_on_accent
                           : (item.destructive ? palette.status_error : palette.text_primary));
        DrawTextBox(canvas, item.label, font, label_color, text_r, TextAlign::Left, true);
    }
    if (content_h > menu_rect.height() + 1.0F) {
        const float max_s = content_h - menu_rect.height();
        const float ratio = std::clamp(menu_rect.height() / content_h, 0.1F, 1.0F);
        const float track_h = std::max(12.0F, menu_rect.height() - 6.0F);
        const float thumb_h = std::max(16.0F, track_h * ratio);
        const float thumb_y =
            menu_rect.top() + 3.0F + (eff_scroll / max_s) * std::max(0.0F, track_h - thumb_h);
        SkPaint sb;
        sb.setAntiAlias(true);
        sb.setColor(ToSkColor(palette.text_muted, 180));
        canvas->drawRRect(
            SkRRect::MakeRectXY(SkRect::MakeXYWH(menu_rect.right() - 4.0F, thumb_y, 2.5F, thumb_h),
                                1.25F, 1.25F),
            sb);
    }
    canvas->restore();

    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_strong));
    canvas->drawRRect(frame, border);

    canvas->restore();
    if (use_layer) {
        canvas->restore();
    }
}

void DrawTreeViewBranches(SkCanvas* canvas, float base_x, float row_y, float row_h,
                          std::uint16_t depth, std::uint32_t branch_mask, bool is_last_sibling,
                          bool is_folder, bool expanded, const ThemePalette& palette) {
    if (canvas == nullptr) {
        return;
    }
    constexpr float kStep = 16.0F;
    const float mid_y = std::floor(row_y + row_h * 0.5F) + 0.5F;

    SkPaint line_paint;
    line_paint.setColor(ToSkColor(palette.border_subtle));
    line_paint.setStrokeWidth(1.0F);

    for (std::uint16_t d = 0; d < depth && d < 32U; ++d) {
        const float lx = std::floor(base_x + static_cast<float>(d) * kStep + 7.0F) + 0.5F;
        if ((branch_mask & (1U << d)) != 0U) {
            canvas->drawLine(lx, row_y, lx, row_y + row_h, line_paint);
        }
    }

    const float cur_x = std::floor(base_x + static_cast<float>(depth) * kStep + 7.0F) + 0.5F;
    if (depth > 0U) {
        const float bot_y = is_last_sibling ? mid_y : (row_y + row_h);
        canvas->drawLine(cur_x, row_y, cur_x, bot_y, line_paint);
        canvas->drawLine(cur_x, mid_y, cur_x + 8.0F, mid_y, line_paint);
    }

    if (is_folder) {
        const SkRect box = SkRect::MakeXYWH(cur_x - 4.5F, mid_y - 4.5F, 9.0F, 9.0F);
        SkPaint fill;
        fill.setColor(ToSkColor(palette.bg_canvas));
        canvas->drawRect(box, fill);

        SkPaint border;
        border.setStyle(SkPaint::kStroke_Style);
        border.setStrokeWidth(1.0F);
        border.setColor(ToSkColor(palette.border_strong));
        canvas->drawRect(box, border);

        SkPaint glyph;
        glyph.setColor(ToSkColor(palette.text_primary));
        glyph.setStrokeWidth(1.0F);
        canvas->drawLine(box.left() + 2.0F, mid_y, box.right() - 2.0F, mid_y, glyph);
        if (!expanded) {
            canvas->drawLine(cur_x, box.top() + 2.0F, cur_x, box.bottom() - 2.0F, glyph);
        }
    }
}

void DrawHarbourLogo(SkCanvas* canvas, SkRect rect, const ThemePalette& palette) {
    if (canvas == nullptr || rect.isEmpty()) {
        return;
    }
    const bool is_dark = palette.bg_surface.r < 128;
    const SkColor left_col =
        is_dark ? SkColorSetARGB(255, 0xDC, 0xE6, 0xEE) : SkColorSetARGB(255, 0x12, 0x2C, 0x3A);
    const SkColor right_col =
        is_dark ? SkColorSetARGB(255, 0x3A, 0x9A, 0xD9) : SkColorSetARGB(255, 0x1E, 0x6F, 0x9F);

    const float side = std::min(rect.width(), rect.height());
    const float x0 = rect.left() + (rect.width() - side) * 0.5F;
    const float y0 = rect.top() + (rect.height() - side) * 0.5F;
    auto pt = [&](float gx, float gy) {
        return SkPoint::Make(x0 + (gx / 24.0F) * side, y0 + (gy / 24.0F) * side);
    };

    SkPaint left_paint;
    left_paint.setAntiAlias(true);
    left_paint.setColor(left_col);

    SkPaint right_paint;
    right_paint.setAntiAlias(true);
    right_paint.setColor(right_col);

    SkPathBuilder left_pb;
    left_pb.moveTo(pt(2.0F, 2.0F));
    left_pb.lineTo(pt(7.0F, 2.0F));
    left_pb.lineTo(pt(7.0F, 6.0F));
    left_pb.lineTo(pt(14.0F, 6.0F));
    left_pb.lineTo(pt(14.0F, 8.0F));
    left_pb.lineTo(pt(11.0F, 11.0F));
    left_pb.lineTo(pt(7.0F, 11.0F));
    left_pb.lineTo(pt(7.0F, 19.0F));
    left_pb.lineTo(pt(2.0F, 19.0F));
    left_pb.close();
    canvas->drawPath(left_pb.detach(), left_paint);

    SkPathBuilder right_pb;
    right_pb.moveTo(pt(22.0F, 22.0F));
    right_pb.lineTo(pt(17.0F, 22.0F));
    right_pb.lineTo(pt(17.0F, 18.0F));
    right_pb.lineTo(pt(10.0F, 18.0F));
    right_pb.lineTo(pt(10.0F, 16.0F));
    right_pb.lineTo(pt(13.0F, 13.0F));
    right_pb.lineTo(pt(17.0F, 13.0F));
    right_pb.lineTo(pt(17.0F, 5.0F));
    right_pb.lineTo(pt(22.0F, 5.0F));
    right_pb.close();
    canvas->drawPath(right_pb.detach(), right_paint);
}

} // namespace harbour
