#include "ui/speed_chart.hpp"

#include "ui/widget_state.hpp"
#include "ui/widgets.hpp"

#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"

#include <algorithm>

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

    const SkRect plot = SkRect::MakeLTRB(
        rect.left() + 8.0F, rect.top() + 20.0F, rect.right() - 8.0F, rect.bottom() - 8.0F
    );

    SkPaint grid;
    grid.setColor(ToSkColor(palette.border_subtle, 110));
    grid.setStrokeWidth(1.0F);
    canvas->drawLine(plot.left(), plot.centerY(), plot.right(), plot.centerY(), grid);

    std::uint64_t peak = 0;
    for (const auto& s : samples_) {
        peak = std::max({peak, s.down_bps, s.up_bps});
    }

    const std::string peak_label = "Peak " + FormatSpeed(peak);
    DrawTextBox(
        canvas,
        peak_label,
        font,
        palette.text_secondary,
        SkRect::MakeXYWH(rect.left() + 8.0F, rect.top() + 4.0F, rect.width() - 16.0F, 16.0F),
        TextAlign::Right,
        true
    );

    if (samples_.size() < 2 || peak == 0) {
        return;
    }

    auto draw_series = [&](bool is_down, ColorRgba color) {
        SkPathBuilder line_pb;
        SkPathBuilder fill_pb;
        const float dx = plot.width() / static_cast<float>(kMaxSamples - 1U);
        const std::size_t offset = kMaxSamples - samples_.size();

        for (std::size_t i = 0; i < samples_.size(); ++i) {
            const double val = static_cast<double>(is_down ? samples_[i].down_bps : samples_[i].up_bps);
            const float norm = static_cast<float>(std::clamp(val / static_cast<double>(peak), 0.0, 1.0));
            const float x = plot.left() + static_cast<float>(offset + i) * dx;
            const float y = plot.bottom() - norm * plot.height();
            if (i == 0) {
                line_pb.moveTo(x, y);
                fill_pb.moveTo(x, plot.bottom());
                fill_pb.lineTo(x, y);
            } else {
                line_pb.lineTo(x, y);
                fill_pb.lineTo(x, y);
            }
            if (i + 1U == samples_.size()) {
                fill_pb.lineTo(x, plot.bottom());
                fill_pb.close();
            }
        }

        SkPaint fill_paint;
        fill_paint.setAntiAlias(true);
        fill_paint.setColor(ToSkColor(color, 44));
        canvas->drawPath(fill_pb.detach(), fill_paint);

        SkPaint line_paint;
        line_paint.setAntiAlias(true);
        line_paint.setStyle(SkPaint::kStroke_Style);
        line_paint.setStrokeWidth(1.75F);
        line_paint.setColor(ToSkColor(color));
        canvas->drawPath(line_pb.detach(), line_paint);
    };

    draw_series(false, palette.status_seeding);
    draw_series(true, palette.status_downloading);
}

} // namespace harbour
