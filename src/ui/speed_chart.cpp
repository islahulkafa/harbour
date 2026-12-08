#include "ui/speed_chart.hpp"

#include "ui/widget_state.hpp"
#include "ui/widgets.hpp"

#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/effects/SkGradient.h"

#include <algorithm>
#include <vector>

namespace harbour {

void SpeedChart::Clear() {
    samples_.clear();
}

void SpeedChart::PushSample(std::uint64_t down_bps, std::uint64_t up_bps) {
    if (samples_.size() >= kMaxSamples) {
        samples_.pop_front();
    }
    samples_.push_back(Sample{down_bps, up_bps});
}

void SpeedChart::Draw(
    SkCanvas* canvas,
    SkRect rect,
    const SkFont& font,
    const ThemePalette& palette
) const {
    if (canvas == nullptr || rect.width() <= 24.0F || rect.height() <= 24.0F) {
        return;
    }

    const SkRRect frame = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), border);

    const std::uint64_t latest_down = samples_.empty() ? 0ULL : samples_.back().down_bps;
    const std::uint64_t latest_up = samples_.empty() ? 0ULL : samples_.back().up_bps;
    const std::string dl_lbl = "Down " + FormatSpeed(latest_down);
    const std::string ul_lbl = "Up " + FormatSpeed(latest_up);

    const float hdr_y = rect.top() + 8.0F;
    float lx = rect.left() + 12.0F;
    auto draw_legend_item = [&](ColorRgba dot_col, std::string_view text) {
        SkPaint dp;
        dp.setAntiAlias(true);
        dp.setColor(ToSkColor(dot_col));
        canvas->drawCircle(lx + 3.0F, hdr_y + 8.0F, 3.0F, dp);
        lx += 10.0F;
        const float tw = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
        DrawTextBox(
            canvas, text, font, palette.text_secondary,
            SkRect::MakeXYWH(lx, hdr_y, tw + 4.0F, 16.0F), TextAlign::Left, false
        );
        lx += tw + 14.0F;
    };
    draw_legend_item(palette.status_downloading, dl_lbl);
    draw_legend_item(palette.status_seeding, ul_lbl);

    std::uint64_t peak = 0;
    for (const auto& s : samples_) {
        peak = std::max({peak, s.down_bps, s.up_bps});
    }
    const std::string peak_label = "Peak " + FormatSpeed(peak);
    const float peak_left = std::max(lx + 8.0F, rect.left() + 12.0F);
    if (rect.right() - 12.0F > peak_left + 32.0F) {
        DrawTextBox(
            canvas,
            peak_label,
            font,
            palette.text_muted,
            SkRect::MakeLTRB(peak_left, hdr_y, rect.right() - 12.0F, hdr_y + 16.0F),
            TextAlign::Right,
            true
        );
    }

    const SkRect plot = SkRect::MakeLTRB(
        rect.left() + 12.0F, rect.top() + 32.0F, rect.right() - 12.0F, rect.bottom() - 12.0F
    );
    if (plot.height() <= 8.0F) {
        return;
    }

    SkPaint grid;
    grid.setColor(ToSkColor(palette.border_subtle, 140));
    grid.setStrokeWidth(1.0F);
    canvas->drawLine(plot.left(), plot.top(), plot.right(), plot.top(), grid);
    canvas->drawLine(plot.left(), plot.centerY(), plot.right(), plot.centerY(), grid);
    canvas->drawLine(plot.left(), plot.bottom(), plot.right(), plot.bottom(), grid);

    if (samples_.size() < 2 || peak == 0) {
        DrawTextBox(
            canvas,
            "Waiting for transfer activity",
            font,
            palette.text_muted,
            plot,
            TextAlign::Center,
            true
        );
        return;
    }

    auto draw_series = [&](bool is_down, ColorRgba color) {
        std::vector<SkPoint> pts;
        pts.reserve(samples_.size());
        const float dx = plot.width() / static_cast<float>(kMaxSamples - 1U);
        const std::size_t offset = kMaxSamples - samples_.size();

        for (std::size_t i = 0; i < samples_.size(); ++i) {
            const double val = static_cast<double>(is_down ? samples_[i].down_bps : samples_[i].up_bps);
            const float norm = static_cast<float>(std::clamp(val / static_cast<double>(peak), 0.0, 1.0));
            const float x = plot.left() + static_cast<float>(offset + i) * dx;
            const float y = plot.bottom() - norm * plot.height();
            pts.push_back(SkPoint::Make(x, y));
        }

        SkPathBuilder line_pb;
        SkPathBuilder fill_pb;
        line_pb.moveTo(pts.front());
        fill_pb.moveTo(pts.front().fX, plot.bottom());
        fill_pb.lineTo(pts.front());
        for (std::size_t i = 1; i < pts.size(); ++i) {
            const float mid_x = (pts[i - 1U].fX + pts[i].fX) * 0.5F;
            line_pb.cubicTo(mid_x, pts[i - 1U].fY, mid_x, pts[i].fY, pts[i].fX, pts[i].fY);
            fill_pb.cubicTo(mid_x, pts[i - 1U].fY, mid_x, pts[i].fY, pts[i].fX, pts[i].fY);
        }
        fill_pb.lineTo(pts.back().fX, plot.bottom());
        fill_pb.close();

        canvas->save();
        canvas->clipRect(plot.makeOutset(0.0F, 1.5F));

        const SkPoint grad_pts[2]{{plot.left(), plot.top()}, {plot.left(), plot.bottom()}};
        const SkColor4f grad_cols[2]{
            SkColor4f::FromColor(ToSkColor(color, 72)),
            SkColor4f::FromColor(ToSkColor(color, 0))
        };
        const SkGradient grad(SkGradient::Colors(grad_cols, SkTileMode::kClamp), {});
        SkPaint fill_paint;
        fill_paint.setAntiAlias(true);
        fill_paint.setShader(SkShaders::LinearGradient(grad_pts, grad));
        canvas->drawPath(fill_pb.detach(), fill_paint);

        SkPaint line_paint;
        line_paint.setAntiAlias(true);
        line_paint.setStyle(SkPaint::kStroke_Style);
        line_paint.setStrokeWidth(1.75F);
        line_paint.setStrokeCap(SkPaint::kRound_Cap);
        line_paint.setStrokeJoin(SkPaint::kRound_Join);
        line_paint.setColor(ToSkColor(color));
        canvas->drawPath(line_pb.detach(), line_paint);

        canvas->restore();
    };

    draw_series(false, palette.status_seeding);
    draw_series(true, palette.status_downloading);
}

} // namespace harbour
