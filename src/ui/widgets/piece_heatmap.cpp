#include "ui/widgets/piece_heatmap.hpp"

#include "ui/widgets/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace harbour {

void DrawPieceHeatmap(SkCanvas* canvas, SkRect rect, const std::vector<bool>& have_pieces,
                      const std::vector<std::uint32_t>& availability, const ThemePalette& palette,
                      const SkFont* label_font) {
    if (canvas == nullptr || rect.width() <= 8.0F || rect.height() <= 8.0F) {
        return;
    }

    SkRect bar_rect = rect;
    if (label_font != nullptr && rect.height() >= 40.0F) {
        std::size_t have_total = 0;
        for (bool has : have_pieces) {
            if (has) {
                ++have_total;
            }
        }
        const std::string cap = have_pieces.empty()
                                    ? "Pieces pending"
                                    : std::format("Pieces {} / {}", have_total, have_pieces.size());
        const float cap_w =
            rect.width() >= 220.0F ? std::min(rect.width() * 0.45F, 130.0F) : rect.width();
        DrawTextBox(canvas, cap, *label_font, palette.text_muted,
                    SkRect::MakeXYWH(rect.left(), rect.top(), cap_w, 16.0F), TextAlign::Left, true);
        if (rect.width() >= 260.0F) {
            float rx = rect.right();
            auto draw_key = [&](std::string_view text, ColorRgba col) {
                const float tw =
                    label_font->measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
                rx -= tw;
                DrawTextBox(canvas, text, *label_font, palette.text_muted,
                            SkRect::MakeXYWH(rx, rect.top(), tw + 2.0F, 16.0F), TextAlign::Left,
                            false);
                rx -= 9.0F;
                SkPaint dp;
                dp.setAntiAlias(true);
                dp.setColor(ToSkColor(col));
                canvas->drawCircle(rx + 2.5F, rect.top() + 8.0F, 2.5F, dp);
                rx -= 10.0F;
            };
            draw_key("Swarm", ColorRgba{palette.accent_primary.r, palette.accent_primary.g,
                                        palette.accent_primary.b, 140});
            draw_key("Partial", palette.status_downloading);
            draw_key("Have", palette.status_seeding);
        }
        bar_rect = SkRect::MakeLTRB(rect.left(), rect.top() + 20.0F, rect.right(), rect.bottom());
    }

    const SkRRect frame = SkRRect::MakeRectXY(bar_rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkRect border_rect = bar_rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), border);

    if (have_pieces.empty()) {
        return;
    }

    const SkRect inner = SkRect::MakeLTRB(bar_rect.left() + 4.0F, bar_rect.top() + 4.0F,
                                          bar_rect.right() - 4.0F, bar_rect.bottom() - 4.0F);
    const std::size_t piece_count = have_pieces.size();
    const std::size_t buckets = std::min(
        piece_count, std::max<std::size_t>(1U, static_cast<std::size_t>(inner.width() / 4.0F)));
    const float cell_w = inner.width() / static_cast<float>(buckets);

    canvas->save();
    canvas->clipRRect(SkRRect::MakeRectXY(inner, 2.0F, 2.0F), true);
    for (std::size_t b = 0; b < buckets; ++b) {
        const std::size_t p_begin = (b * piece_count) / buckets;
        const std::size_t p_end = std::max(p_begin + 1U, ((b + 1U) * piece_count) / buckets);

        std::size_t have_cnt = 0;
        std::uint32_t max_avail = 0;
        for (std::size_t p = p_begin; p < p_end; ++p) {
            if (have_pieces[p]) {
                ++have_cnt;
            }
            if (p < availability.size()) {
                max_avail = std::max(max_avail, availability[p]);
            }
        }

        ColorRgba cell_color = palette.bg_elevated;
        if (have_cnt == (p_end - p_begin)) {
            cell_color = palette.status_seeding;
        } else if (have_cnt > 0) {
            cell_color = palette.status_downloading;
        } else if (max_avail >= 2) {
            cell_color = palette.accent_primary;
            cell_color.a = 95;
        } else if (max_avail == 1) {
            cell_color = palette.status_paused;
            cell_color.a = 120;
        } else {
            cell_color = palette.bg_elevated;
        }

        SkPaint cell_paint;
        cell_paint.setAntiAlias(true);
        cell_paint.setColor(ToSkColor(cell_color));
        const float cx = inner.left() + static_cast<float>(b) * cell_w;
        const float draw_w = std::max(1.0F, cell_w - (cell_w > 3.5F ? 1.0F : 0.0F));
        const SkRect cr = SkRect::MakeXYWH(cx, inner.top(), draw_w, inner.height());
        if (draw_w >= 4.0F) {
            canvas->drawRRect(SkRRect::MakeRectXY(cr, 1.5F, 1.5F), cell_paint);
        } else {
            canvas->drawRect(cr, cell_paint);
        }
    }
    canvas->restore();
}

} // namespace harbour
