#include "ui/widgets.hpp"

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
        const float w =
            font.measureText(text.data(), safe_mid, SkTextEncoding::kUTF8) + ell_w;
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

void DrawTextBox(
    SkCanvas* canvas,
    std::string_view text,
    const SkFont& font,
    ColorRgba color,
    SkRect rect,
    TextAlign align,
    bool ellipsize
) {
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
    canvas->drawSimpleText(
        shown.data(), shown.size(), SkTextEncoding::kUTF8, x, BaselineY(font, rect), font, paint
    );
}

void DrawToolbarButton(
    SkCanvas* canvas,
    SkRect rect,
    std::string_view label,
    const SkFont& font,
    const ThemePalette& palette,
    bool hovered,
    bool active,
    bool enabled,
    bool primary,
    bool destructive
) {
    if (canvas == nullptr) {
        return;
    }
    ColorRgba bg = palette.bg_elevated;
    ColorRgba fg = palette.text_primary;
    ColorRgba border = palette.border_subtle;

    if (destructive) {
        bg = palette.status_error;
        fg = palette.text_on_accent;
        border = palette.status_error;
    } else if (primary) {
        bg = palette.accent_primary;
        fg = palette.text_on_accent;
        border = palette.accent_primary;
    } else if (active) {
        bg = palette.bg_selected;
        border = palette.border_strong;
    }
    if (hovered && enabled) {
        if (destructive) {
            bg = LerpColor(palette.status_error, palette.text_on_accent, 0.12F);
            border = bg;
        } else if (primary) {
            bg = LerpColor(palette.accent_primary, palette.text_on_accent, 0.10F);
            border = bg;
        } else {
            bg = LerpColor(palette.bg_elevated, palette.text_primary, 0.06F);
            border = palette.border_strong;
        }
    }
    if (!enabled) {
        fg = palette.text_muted;
        bg = palette.bg_surface;
        border = palette.border_subtle;
    }

    const SkRRect rrect = SkRRect::MakeRectXY(rect, 6.0F, 6.0F);
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(ToSkColor(bg));
    canvas->drawRRect(rrect, fill);

    if (enabled && palette.bg_canvas.r < 64) {
        SkPaint top_hl;
        top_hl.setColor(SkColorSetARGB(primary || destructive ? 28 : 16, 255, 255, 255));
        canvas->drawLine(rect.left() + 6.0F, rect.top() + 1.0F, rect.right() - 6.0F, rect.top() + 1.0F, top_hl);
    }

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(border));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 5.5F, 5.5F), stroke);

    SkRect text_rect = rect;
    text_rect.inset(12.0F, 0.0F);
    DrawTextBox(canvas, label, font, fg, text_rect, TextAlign::Center, true);
}

void DrawIconButton(
    SkCanvas* canvas,
    SkRect rect,
    IconId icon,
    const ThemePalette& palette,
    bool hovered,
    bool active,
    bool enabled,
    bool primary,
    float hover_t
) {
    if (canvas == nullptr) {
        return;
    }
    const float ht = hover_t >= 0.0F ? std::clamp(hover_t, 0.0F, 1.0F) : (hovered ? 1.0F : 0.0F);
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 6.0F, 6.0F);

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
        fill.setColor(ToSkColor(palette.bg_selected));
        canvas->drawRRect(rrect, fill);

        SkRect br = rect;
        br.inset(0.5F, 0.5F);
        SkPaint border;
        border.setAntiAlias(true);
        border.setStyle(SkPaint::kStroke_Style);
        border.setStrokeWidth(1.0F);
        border.setColor(ToSkColor(palette.accent_primary, 140));
        canvas->drawRRect(SkRRect::MakeRectXY(br, 5.5F, 5.5F), border);
    } else if (enabled && ht > 0.01F) {
        SkPaint fill;
        fill.setAntiAlias(true);
        fill.setColor(ToSkColor(palette.bg_elevated, static_cast<std::uint8_t>(255.0F * ht)));
        canvas->drawRRect(rrect, fill);
    }

    ColorRgba fg = primary ? palette.text_on_accent
                           : (active ? palette.accent_primary : palette.text_primary);
    if (!enabled) {
        fg = palette.text_muted;
        fg.a = 110;
    }

    const SkRect icon_box = SkRect::MakeXYWH(
        rect.centerX() - 8.0F, rect.centerY() - 8.0F, 16.0F, 16.0F
    );
    DrawIcon(canvas, icon, icon_box, fg, 1.5F);
}

void DrawTooltip(
    SkCanvas* canvas,
    SkRect anchor_rect,
    float window_w,
    std::string_view text,
    const SkFont& font,
    const ThemePalette& palette,
    float opacity
) {
    const float alpha = std::clamp(opacity, 0.0F, 1.0F);
    if (canvas == nullptr || text.empty() || alpha <= 0.01F) {
        return;
    }
    const bool use_layer = alpha < 0.99F;
    if (use_layer) {
        canvas->saveLayerAlpha(nullptr, static_cast<std::uint8_t>(alpha * 255.0F));
    }
    const float text_w = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
    const float tip_w = text_w + 18.0F;
    const float tip_h = 26.0F;
    const float raw_x = anchor_rect.centerX() - tip_w * 0.5F;
    const float x = std::clamp(raw_x, 8.0F, std::max(8.0F, window_w - tip_w - 8.0F));
    const float y = anchor_rect.bottom() + 6.0F;
    const SkRect tip_rect = SkRect::MakeXYWH(x, y, tip_w, tip_h);
    const SkRRect rrect = SkRRect::MakeRectXY(tip_rect, 5.0F, 5.0F);

    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRRect(rrect, bg);

    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    stroke.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(rrect, stroke);

    DrawTextBox(canvas, text, font, palette.text_primary, tip_rect, TextAlign::Center, false);
    if (use_layer) {
        canvas->restore();
    }
}

void DrawSearchInput(
    SkCanvas* canvas,
    SkRect rect,
    const TextInputState& input,
    const SkFont& font,
    const ThemePalette& palette,
    bool show_cursor,
    bool leading_search_icon,
    bool enabled
) {
    if (canvas == nullptr) {
        return;
    }
    const SkRRect rrect = SkRRect::MakeRectXY(rect, 6.0F, 6.0F);
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(ToSkColor(enabled ? palette.bg_canvas : palette.bg_surface));
    canvas->drawRRect(rrect, fill);

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    const SkRRect border_rrect = SkRRect::MakeRectXY(border_rect, 5.5F, 5.5F);
    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.0F);
    const ColorRgba border_col = (enabled && input.focused)
        ? palette.accent_primary
        : (enabled ? palette.border_subtle : palette.border_subtle);
    stroke.setColor(ToSkColor(border_col, enabled ? 255 : 140));
    canvas->drawRRect(border_rrect, stroke);

    if (leading_search_icon) {
        const SkRect icon_box = SkRect::MakeXYWH(
            rect.left() + 10.0F, rect.centerY() - 8.0F, 16.0F, 16.0F
        );
        DrawIcon(
            canvas,
            IconId::Search,
            icon_box,
            input.focused ? palette.text_secondary : palette.text_muted,
            1.5F
        );
    }

    SkRect inner = rect;
    inner.inset(12.0F, 2.0F);
    if (leading_search_icon) {
        inner = SkRect::MakeLTRB(inner.left() + 22.0F, inner.top(), inner.right(), inner.bottom());
    }
    canvas->save();
    canvas->clipRect(inner);

    const float base_y = BaselineY(font, inner);
    if (input.text.empty()) {
        DrawTextBox(
            canvas, input.placeholder, font, palette.text_muted, inner, TextAlign::Left, true
        );
    } else {
        const auto [sel_lo, sel_hi] = input.SelectionRange();
        const float prefix_w =
            font.measureText(input.text.data(), sel_lo, SkTextEncoding::kUTF8);
        const float sel_end_w =
            font.measureText(input.text.data(), sel_hi, SkTextEncoding::kUTF8);
        const float cursor_w =
            font.measureText(input.text.data(), std::min(input.cursor, input.text.size()), SkTextEncoding::kUTF8);
        const float scroll_x = std::max(0.0F, cursor_w - inner.width() + 6.0F);
        const float draw_x = inner.x() - scroll_x;

        if (sel_lo != sel_hi && input.focused && enabled) {
            SkPaint sel_paint;
            sel_paint.setColor(ToSkColor(palette.bg_selected));
            canvas->drawRect(
                SkRect::MakeLTRB(
                    draw_x + prefix_w, inner.top() + 3.0F, draw_x + sel_end_w, inner.bottom() - 3.0F
                ),
                sel_paint
            );
        }

        SkPaint text_paint;
        text_paint.setAntiAlias(true);
        text_paint.setColor(ToSkColor(enabled ? palette.text_primary : palette.text_muted));
        canvas->drawSimpleText(
            input.text.data(),
            input.text.size(),
            SkTextEncoding::kUTF8,
            draw_x,
            base_y,
            font,
            text_paint
        );
    }

    if (enabled && input.focused && show_cursor) {
        const std::size_t safe_cur = std::min(input.cursor, input.text.size());
        const float cursor_w =
            font.measureText(input.text.data(), safe_cur, SkTextEncoding::kUTF8);
        const float scroll_x = std::max(0.0F, cursor_w - inner.width() + 6.0F);
        const float cx = inner.x() + cursor_w - scroll_x;
        SkPaint cur_paint;
        cur_paint.setColor(ToSkColor(palette.accent_primary));
        cur_paint.setStrokeWidth(1.5F);
        canvas->drawLine(cx, inner.top() + 4.0F, cx, inner.bottom() - 4.0F, cur_paint);
    }
    canvas->restore();
}

float DrawKeycap(
    SkCanvas* canvas,
    float x,
    float y,
    std::string_view label,
    const SkFont& font,
    const ThemePalette& palette
) {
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

void DrawDialogFooter(
    SkCanvas* canvas,
    SkRect content,
    float footer_y,
    const ThemePalette& palette
) {
    if (canvas == nullptr) {
        return;
    }
    SkPaint sep;
    sep.setColor(ToSkColor(palette.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(content.left() - 20.0F, footer_y, content.right() + 20.0F, footer_y, sep);
}

void DrawTabBar(
    SkCanvas* canvas,
    SkRect rect,
    std::span<const std::string_view> labels,
    std::size_t active_tab,
    std::optional<std::size_t> hovered_tab,
    const SkFont& font,
    const ThemePalette& palette,
    std::optional<float> active_indicator_x,
    std::span<const float> hover_alphas
) {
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
            rect.x() + kPadLeft + static_cast<float>(i) * tab_w, rect.y(), tab_w, rect.height()
        );
        const bool is_active = (i == active_tab);
        const bool is_hover = hovered_tab.has_value() && *hovered_tab == i;
        const float hover_t =
            (i < hover_alphas.size()) ? std::clamp(hover_alphas[i], 0.0F, 1.0F) : (is_hover ? 1.0F : 0.0F);
        if (!is_active && hover_t > 0.01F) {
            SkRect pill = tab_rect;
            pill.inset(4.0F, 4.0F);
            SkPaint hover_bg;
            hover_bg.setAntiAlias(true);
            hover_bg.setColor(ToSkColor(palette.bg_elevated, static_cast<std::uint8_t>(hover_t * 255.0F)));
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
            SkRRect::MakeRectXY(
                SkRect::MakeXYWH(ind_x, rect.bottom() - 2.0F, ind_w, 2.0F), 1.0F, 1.0F
            ),
            indicator
        );
    }
}

float TabBarActiveIndicatorX(
    SkRect rect,
    std::size_t tab_count,
    std::size_t active_tab
) noexcept {
    if (tab_count == 0U) {
        return rect.left();
    }
    constexpr float kPadLeft = 12.0F;
    const float usable_w = std::max(0.0F, rect.width() - kPadLeft * 2.0F);
    const float tab_w = std::min(100.0F, usable_w / static_cast<float>(tab_count));
    const float ind_w = std::max(16.0F, tab_w - 28.0F);
    const float tab_center_x = rect.x() + kPadLeft + (static_cast<float>(active_tab) + 0.5F) * tab_w;
    return tab_center_x - ind_w * 0.5F;
}

std::optional<std::size_t> HitTestTabBar(
    SkRect rect,
    std::size_t tab_count,
    float x,
    float y
) noexcept {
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

void DrawCheckbox(
    SkCanvas* canvas,
    SkRect rect,
    bool checked,
    std::string_view label,
    const SkFont& font,
    const ThemePalette& palette,
    float check_t
) {
    if (canvas == nullptr) {
        return;
    }
    const float t = check_t >= 0.0F ? std::clamp(check_t, 0.0F, 1.0F) : (checked ? 1.0F : 0.0F);
    const float box_size = 16.0F;
    const float box_y = rect.y() + (rect.height() - box_size) * 0.5F;
    const SkRect box = SkRect::MakeXYWH(rect.x(), box_y, box_size, box_size);
    const SkRRect rbox = SkRRect::MakeRectXY(box, 4.0F, 4.0F);

    SkPaint box_paint;
    box_paint.setAntiAlias(true);
    box_paint.setColor(ToSkColor(LerpColor(palette.bg_canvas, palette.accent_primary, t)));
    canvas->drawRRect(rbox, box_paint);

    if (t < 0.99F) {
        SkRect br = box;
        br.inset(0.5F, 0.5F);
        SkPaint border_paint;
        border_paint.setAntiAlias(true);
        border_paint.setStyle(SkPaint::kStroke_Style);
        border_paint.setStrokeWidth(1.0F);
        border_paint.setColor(ToSkColor(LerpColor(palette.border_strong, palette.accent_primary, t)));
        canvas->drawRRect(SkRRect::MakeRectXY(br, 3.5F, 3.5F), border_paint);
    }

    if (t > 0.01F) {
        SkPathBuilder pb;
        pb.moveTo(box.left() + 3.5F, box.centerY() + 0.5F);
        pb.lineTo(box.left() + 6.8F, box.bottom() - 4.0F);
        pb.lineTo(box.right() - 3.5F, box.top() + 4.0F);
        const SkPath check = pb.detach();

        SkPaint tick;
        tick.setAntiAlias(true);
        tick.setStyle(SkPaint::kStroke_Style);
        tick.setStrokeWidth(1.5F);
        tick.setStrokeCap(SkPaint::kRound_Cap);
        tick.setStrokeJoin(SkPaint::kRound_Join);
        tick.setColor(ToSkColor(palette.text_on_accent, static_cast<std::uint8_t>(t * 255.0F)));
        canvas->drawPath(check, tick);
    }

    if (!label.empty()) {
        const SkRect text_rect =
            SkRect::MakeLTRB(box.right() + 8.0F, rect.top(), rect.right(), rect.bottom());
        DrawTextBox(canvas, label, font, palette.text_primary, text_rect, TextAlign::Left, true);
    }
}

void DrawProgressBar(
    SkCanvas* canvas,
    SkRect rect,
    double progress,
    ColorRgba fill_color,
    const SkFont& font,
    const ThemePalette& palette,
    bool show_label
) {
    if (canvas == nullptr || rect.width() <= 8.0F) {
        return;
    }
    const double clamped = std::clamp(progress, 0.0, 1.0);
    const float label_w = (show_label && rect.width() >= 76.0F) ? 44.0F : 0.0F;
    const float bar_w = std::max(8.0F, rect.width() - (label_w > 0.0F ? label_w + 8.0F : 0.0F));
    const SkRect bar = SkRect::MakeXYWH(rect.x(), rect.centerY() - 3.0F, bar_w, 6.0F);
    const SkRRect rbar = SkRRect::MakeRectXY(bar, 3.0F, 3.0F);

    SkPaint track;
    track.setAntiAlias(true);
    track.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRRect(rbar, track);

    if (clamped > 0.001) {
        canvas->save();
        canvas->clipRRect(rbar, true);
        SkPaint fill;
        fill.setAntiAlias(true);
        fill.setColor(ToSkColor(fill_color));
        canvas->drawRect(
            SkRect::MakeXYWH(
                bar.x(), bar.y(), bar.width() * static_cast<float>(clamped), bar.height()
            ),
            fill
        );
        canvas->restore();
    }

    if (label_w > 0.0F) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.1f%%", clamped * 100.0);
        const SkRect text_rect =
            SkRect::MakeXYWH(bar.right() + 8.0F, rect.y(), label_w, rect.height());
        DrawTextBox(canvas, buf, font, palette.text_secondary, text_rect, TextAlign::Right, false);
    }
}

void DrawSplitHandle(
    SkCanvas* canvas,
    SkRect rect,
    bool hovered_or_dragging,
    const ThemePalette& palette
) {
    if (canvas == nullptr) {
        return;
    }
    SkPaint bg;
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(rect, bg);

    SkPaint line;
    line.setColor(ToSkColor(
        hovered_or_dragging ? palette.text_secondary : palette.border_subtle,
        hovered_or_dragging ? 160 : 255
    ));
    const float h = hovered_or_dragging ? 2.0F : 1.0F;
    const float cy = rect.centerY() - h * 0.5F;
    canvas->drawRect(SkRect::MakeXYWH(rect.left(), cy, rect.width(), h), line);
}

void LayoutContextMenu(
    std::vector<ContextMenuItem>& items,
    SkRect& out_menu_rect,
    float anchor_x,
    float anchor_y,
    float viewport_w,
    float viewport_h,
    const SkFont& font,
    float min_width
) {
    constexpr float kPadY = 4.0F;
    constexpr float kItemH = 32.0F;
    constexpr float kSepH = 8.0F;
    constexpr float kLeftGutter = 36.0F;
    constexpr float kRightPad = 16.0F;

    float max_label_w = 0.0F;
    float total_h = kPadY * 2.0F;
    for (const auto& item : items) {
        if (item.is_separator) {
            total_h += kSepH;
        } else {
            total_h += kItemH;
            const float w = font.measureText(
                item.label.data(), item.label.size(), SkTextEncoding::kUTF8
            );
            max_label_w = std::max(max_label_w, w);
        }
    }

    const float menu_w = std::max(min_width, std::ceil(kLeftGutter + max_label_w + kRightPad));
    const float mx = std::min(anchor_x, std::max(4.0F, viewport_w - menu_w - 8.0F));
    const float my = std::min(anchor_y, std::max(4.0F, viewport_h - total_h - 8.0F));
    out_menu_rect = SkRect::MakeXYWH(mx, my, menu_w, total_h);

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

void DrawContextMenu(
    SkCanvas* canvas,
    SkRect menu_rect,
    std::span<const ContextMenuItem> items,
    float mouse_x,
    float mouse_y,
    const SkFont& font,
    const ThemePalette& palette,
    float reveal_t
) {
    const float alpha = std::clamp(reveal_t, 0.0F, 1.0F);
    if (canvas == nullptr || items.empty() || alpha <= 0.01F) {
        return;
    }

    const bool use_layer = alpha < 0.99F;
    if (use_layer) {
        canvas->saveLayerAlpha(nullptr, static_cast<std::uint8_t>(alpha * 255.0F));
    }
    const float dy = -(1.0F - alpha) * 3.0F;
    canvas->save();
    canvas->translate(0.0F, dy);

    SkPaint shadow;
    shadow.setAntiAlias(true);
    shadow.setColor(SkColorSetARGB(48, 0, 0, 0));
    SkRect shadow_rect = menu_rect;
    shadow_rect.offset(0.0F, 3.0F);
    canvas->drawRRect(SkRRect::MakeRectXY(shadow_rect, 8.0F, 8.0F), shadow);

    const SkRRect frame = SkRRect::MakeRectXY(menu_rect, 8.0F, 8.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRRect(frame, bg);

    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(frame, border);

    for (const auto& item : items) {
        if (item.is_separator) {
            SkPaint sep;
            sep.setColor(ToSkColor(palette.border_subtle));
            const float sy = item.rect.centerY();
            canvas->drawLine(
                item.rect.left() + 8.0F, sy, item.rect.right() - 8.0F, sy, sep
            );
            continue;
        }

        const bool hovered = item.rect.contains(mouse_x, mouse_y);
        if (hovered) {
            SkPaint hover;
            hover.setAntiAlias(true);
            hover.setColor(
                item.destructive ? ToSkColor(palette.status_error, 40) : ToSkColor(palette.bg_selected)
            );
            canvas->drawRRect(SkRRect::MakeRectXY(item.rect, 4.0F, 4.0F), hover);
        }

        if (item.checkable) {
            const SkRect check_rect = SkRect::MakeXYWH(
                item.rect.left() + 8.0F, item.rect.top(), item.rect.width() - 16.0F, item.rect.height()
            );
            DrawCheckbox(
                canvas, check_rect, item.checked, item.label, font, palette, item.check_anim.current
            );
            continue;
        }

        if (item.icon.has_value()) {
            const ColorRgba icon_color = item.destructive
                                             ? palette.status_error
                                             : (hovered ? palette.text_primary : palette.text_secondary);
            const SkRect icon_box = SkRect::MakeXYWH(
                item.rect.left() + 10.0F, item.rect.centerY() - 8.0F, 16.0F, 16.0F
            );
            DrawIcon(canvas, *item.icon, icon_box, icon_color, 1.5F);
        }

        const SkRect text_r = SkRect::MakeLTRB(
            item.rect.left() + 34.0F, item.rect.top(), item.rect.right() - 12.0F, item.rect.bottom()
        );
        DrawTextBox(
            canvas,
            item.label,
            font,
            item.destructive ? palette.status_error : palette.text_primary,
            text_r,
            TextAlign::Left,
            true
        );
    }
    canvas->restore();
    if (use_layer) {
        canvas->restore();
    }
}

} // namespace harbour
