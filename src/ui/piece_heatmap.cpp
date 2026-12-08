#include "ui/piece_heatmap.hpp"

#include "ui/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <cmath>

namespace harbour {

void DrawPieceHeatmap(
    SkCanvas* canvas,
    SkRect rect,
    const std::vector<bool>& have_pieces,
    const std::vector<std::uint32_t>& availability,
    const ThemePalette& palette
) {
    if (canvas == nullptr || rect.width() <= 8.0F || rect.height() <= 8.0F) {
        return;
    }

    const SkRRect frame = SkRRect::MakeRectXY(rect, 6.0F, 6.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(frame, border);

    if (have_pieces.empty()) {
        return;
    }

    const SkRect inner = SkRect::MakeLTRB(
        rect.left() + 4.0F, rect.top() + 4.0F, rect.right() - 4.0F, rect.bottom() - 4.0F
    );
    const std::size_t piece_count = have_pieces.size();
    const std::size_t buckets =
        std::min(piece_count, std::max<std::size_t>(1U, static_cast<std::size_t>(inner.width() / 4.0F)));
    const float cell_w = inner.width() / static_cast<float>(buckets);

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
            cell_color.a = 90;
        } else if (max_avail == 1) {
            cell_color = palette.status_paused;
            cell_color.a = 120;
        } else {
            cell_color = palette.bg_elevated;
        }

        SkPaint cell_paint;
        cell_paint.setColor(ToSkColor(cell_color));
        const float cx = inner.left() + static_cast<float>(b) * cell_w;
        const float draw_w = std::max(1.0F, cell_w - (cell_w > 3.0F ? 1.0F : 0.0F));
        canvas->drawRect(SkRect::MakeXYWH(cx, inner.top(), draw_w, inner.height()), cell_paint);
    }
}

} // namespace harbour
