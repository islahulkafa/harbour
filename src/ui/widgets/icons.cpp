#include "ui/widgets/icons.hpp"

#include "ui/widgets/widgets.hpp"

#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"

#include <algorithm>
#include <cmath>

namespace harbour {

namespace {

[[nodiscard]] SkPaint MakeStrokePaint(ColorRgba color, float stroke_width) {
    SkPaint p;
    p.setAntiAlias(true);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(stroke_width);
    p.setStrokeCap(SkPaint::kRound_Cap);
    p.setStrokeJoin(SkPaint::kRound_Join);
    p.setColor(ToSkColor(color));
    return p;
}

[[nodiscard]] SkPaint MakeFillPaint(ColorRgba color) {
    SkPaint p;
    p.setAntiAlias(true);
    p.setStyle(SkPaint::kFill_Style);
    p.setColor(ToSkColor(color));
    return p;
}

} // namespace

void DrawIcon(SkCanvas* canvas, IconId id, SkRect bounds, ColorRgba color, float stroke_width) {
    if (canvas == nullptr || bounds.width() <= 0.0F || bounds.height() <= 0.0F) {
        return;
    }

    const float side = std::min(bounds.width(), bounds.height());
    const float scale = side / 24.0F;
    const float ox = bounds.x() + (bounds.width() - side) * 0.5F;
    const float oy = bounds.y() + (bounds.height() - side) * 0.5F;

    canvas->save();
    canvas->translate(ox, oy);
    canvas->scale(scale, scale);

    const SkPaint stroke = MakeStrokePaint(color, stroke_width);

    switch (id) {
    case IconId::FilePlus: {
        SkPathBuilder pb;
        pb.moveTo(15.0F, 2.0F);
        pb.lineTo(6.0F, 2.0F);
        pb.quadTo(4.0F, 2.0F, 4.0F, 4.0F);
        pb.lineTo(4.0F, 20.0F);
        pb.quadTo(4.0F, 22.0F, 6.0F, 22.0F);
        pb.lineTo(18.0F, 22.0F);
        pb.quadTo(20.0F, 22.0F, 20.0F, 20.0F);
        pb.lineTo(20.0F, 7.0F);
        pb.close();

        pb.moveTo(14.0F, 2.0F);
        pb.lineTo(14.0F, 6.0F);
        pb.quadTo(14.0F, 8.0F, 16.0F, 8.0F);
        pb.lineTo(20.0F, 8.0F);

        pb.moveTo(9.0F, 15.0F);
        pb.lineTo(15.0F, 15.0F);
        pb.moveTo(12.0F, 12.0F);
        pb.lineTo(12.0F, 18.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Magnet: {
        SkPathBuilder pb;
        pb.moveTo(6.0F, 15.0F);
        pb.lineTo(2.0F, 11.0F);
        pb.lineTo(8.75F, 4.23F);
        pb.arcTo(SkPoint{7.79F, 7.79F}, 0.0F, SkPathBuilder::kSmall_ArcSize, SkPathDirection::kCW,
                 SkPoint{19.75F, 15.23F});
        pb.lineTo(13.0F, 22.0F);
        pb.lineTo(9.0F, 18.0F);
        pb.lineTo(15.39F, 11.64F);
        pb.arcTo(SkPoint{2.14F, 2.14F}, 0.0F, SkPathBuilder::kSmall_ArcSize, SkPathDirection::kCCW,
                 SkPoint{12.39F, 8.64F});
        pb.lineTo(6.0F, 15.0F);

        pb.moveTo(5.0F, 8.0F);
        pb.lineTo(9.0F, 12.0F);
        pb.moveTo(12.0F, 15.0F);
        pb.lineTo(16.0F, 19.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Play: {
        // Solid triangle shifted 1.5px rightward for optical balance
        SkPathBuilder pb;
        pb.moveTo(7.0F, 4.75F);
        pb.quadTo(7.0F, 3.6F, 8.52F, 3.9F);
        pb.lineTo(19.5F, 11.15F);
        pb.quadTo(20.5F, 12.0F, 19.5F, 12.85F);
        pb.lineTo(8.52F, 20.1F);
        pb.quadTo(7.0F, 20.4F, 7.0F, 19.25F);
        pb.close();
        canvas->drawPath(pb.detach(), MakeFillPaint(color));
        break;
    }
    case IconId::Pause: {
        canvas->drawRoundRect(SkRect::MakeXYWH(6.0F, 4.0F, 4.0F, 16.0F), 1.0F, 1.0F, stroke);
        canvas->drawRoundRect(SkRect::MakeXYWH(14.0F, 4.0F, 4.0F, 16.0F), 1.0F, 1.0F, stroke);
        break;
    }
    case IconId::Trash: {
        SkPathBuilder pb;
        pb.moveTo(3.0F, 6.0F);
        pb.lineTo(21.0F, 6.0F);
        pb.moveTo(19.0F, 6.0F);
        pb.lineTo(19.0F, 20.0F);
        pb.quadTo(19.0F, 22.0F, 17.0F, 22.0F);
        pb.lineTo(7.0F, 22.0F);
        pb.quadTo(5.0F, 22.0F, 5.0F, 20.0F);
        pb.lineTo(5.0F, 6.0F);
        pb.moveTo(8.0F, 6.0F);
        pb.lineTo(8.0F, 4.0F);
        pb.quadTo(8.0F, 2.0F, 10.0F, 2.0F);
        pb.lineTo(14.0F, 2.0F);
        pb.quadTo(16.0F, 2.0F, 16.0F, 4.0F);
        pb.lineTo(16.0F, 6.0F);
        pb.moveTo(10.0F, 11.0F);
        pb.lineTo(10.0F, 17.0F);
        pb.moveTo(14.0F, 11.0F);
        pb.lineTo(14.0F, 17.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Settings: {
        canvas->drawCircle(12.0F, 12.0F, 3.0F, stroke);
        SkPathBuilder pb;
        constexpr int kTeeth = 8;
        constexpr float kPi = 3.14159265F;
        constexpr float kRInner = 6.8F;
        constexpr float kROuter = 9.4F;
        for (int i = 0; i < kTeeth; ++i) {
            const float a0 = (static_cast<float>(i) * 2.0F * kPi) / static_cast<float>(kTeeth);
            const float a1 = a0 + 0.16F;
            const float a2 = a0 + 0.28F;
            const float a3 = a0 + 0.50F;
            const float a4 = a0 + 0.62F;
            const auto pt = [](float r, float a) {
                return SkPoint{12.0F + r * std::cos(a), 12.0F + r * std::sin(a)};
            };
            if (i == 0) {
                pb.moveTo(pt(kRInner, a0));
            } else {
                pb.lineTo(pt(kRInner, a0));
            }
            pb.lineTo(pt(kROuter, a1));
            pb.lineTo(pt(kROuter, a2));
            pb.lineTo(pt(kRInner, a3));
            pb.lineTo(pt(kRInner, a4));
        }
        pb.close();
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Search: {
        canvas->drawCircle(11.0F, 11.0F, 8.0F, stroke);
        canvas->drawLine(21.0F, 21.0F, 16.65F, 16.65F, stroke);
        break;
    }
    case IconId::ArrowDown: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 5.0F);
        pb.lineTo(12.0F, 19.0F);
        pb.moveTo(19.0F, 12.0F);
        pb.lineTo(12.0F, 19.0F);
        pb.lineTo(5.0F, 12.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::ArrowUp: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 19.0F);
        pb.lineTo(12.0F, 5.0F);
        pb.moveTo(5.0F, 12.0F);
        pb.lineTo(12.0F, 5.0F);
        pb.lineTo(19.0F, 12.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Network: {
        canvas->drawCircle(12.0F, 5.0F, 2.5F, stroke);
        canvas->drawCircle(5.5F, 18.5F, 2.5F, stroke);
        canvas->drawCircle(18.5F, 18.5F, 2.5F, stroke);
        SkPathBuilder pb;
        pb.moveTo(12.0F, 7.5F);
        pb.lineTo(12.0F, 13.0F);
        pb.moveTo(12.0F, 13.0F);
        pb.lineTo(7.0F, 16.8F);
        pb.moveTo(12.0F, 13.0F);
        pb.lineTo(17.0F, 16.8F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::ChevronUp: {
        SkPathBuilder pb;
        pb.moveTo(18.0F, 15.0F);
        pb.lineTo(12.0F, 9.0F);
        pb.lineTo(6.0F, 15.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::ChevronDown: {
        SkPathBuilder pb;
        pb.moveTo(6.0F, 9.0F);
        pb.lineTo(12.0F, 15.0F);
        pb.lineTo(18.0F, 9.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Layers: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 3.0F);
        pb.lineTo(3.0F, 8.0F);
        pb.lineTo(12.0F, 13.0F);
        pb.lineTo(21.0F, 8.0F);
        pb.close();
        pb.moveTo(3.0F, 12.0F);
        pb.lineTo(12.0F, 17.0F);
        pb.lineTo(21.0F, 12.0F);
        pb.moveTo(3.0F, 16.0F);
        pb.lineTo(12.0F, 21.0F);
        pb.lineTo(21.0F, 16.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::CheckCircle: {
        canvas->drawCircle(12.0F, 12.0F, 9.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(9.0F, 12.0F);
        pb.lineTo(11.0F, 14.0F);
        pb.lineTo(15.0F, 10.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::PauseCircle: {
        canvas->drawCircle(12.0F, 12.0F, 9.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(10.0F, 9.0F);
        pb.lineTo(10.0F, 15.0F);
        pb.moveTo(14.0F, 9.0F);
        pb.lineTo(14.0F, 15.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Activity: {
        SkPathBuilder pb;
        pb.moveTo(22.0F, 12.0F);
        pb.lineTo(18.0F, 12.0F);
        pb.lineTo(15.0F, 19.0F);
        pb.lineTo(9.0F, 5.0F);
        pb.lineTo(6.0F, 12.0F);
        pb.lineTo(2.0F, 12.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::AlertTriangle: {
        SkPathBuilder pb;
        pb.moveTo(10.29F, 3.86F);
        pb.lineTo(2.82F, 17.0F);
        pb.quadTo(2.2F, 18.6F, 4.53F, 20.0F);
        pb.lineTo(19.47F, 20.0F);
        pb.quadTo(21.8F, 18.6F, 21.18F, 17.0F);
        pb.lineTo(13.71F, 3.86F);
        pb.quadTo(12.0F, 2.3F, 10.29F, 3.86F);
        pb.close();

        pb.moveTo(12.0F, 9.0F);
        pb.lineTo(12.0F, 13.0F);
        pb.moveTo(12.0F, 17.0F);
        pb.lineTo(12.01F, 17.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Refresh: {
        SkPathBuilder pb;
        pb.arcTo(SkRect::MakeLTRB(4.0F, 4.0F, 20.0F, 20.0F), -35.0F, -280.0F, true);
        pb.moveTo(20.0F, 4.0F);
        pb.lineTo(20.0F, 9.0F);
        pb.lineTo(15.0F, 9.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Folder: {
        SkPathBuilder pb;
        pb.moveTo(3.0F, 6.5F);
        pb.quadTo(3.0F, 5.0F, 4.5F, 5.0F);
        pb.lineTo(9.0F, 5.0F);
        pb.lineTo(11.0F, 7.5F);
        pb.lineTo(19.5F, 7.5F);
        pb.quadTo(21.0F, 7.5F, 21.0F, 9.0F);
        pb.lineTo(21.0F, 17.5F);
        pb.quadTo(21.0F, 19.0F, 19.5F, 19.0F);
        pb.lineTo(4.5F, 19.0F);
        pb.quadTo(3.0F, 19.0F, 3.0F, 17.5F);
        pb.close();
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Copy: {
        canvas->drawRoundRect(SkRect::MakeXYWH(9.0F, 9.0F, 11.0F, 11.0F), 2.0F, 2.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(5.0F, 15.0F);
        pb.lineTo(4.5F, 15.0F);
        pb.quadTo(3.5F, 15.0F, 3.5F, 14.0F);
        pb.lineTo(3.5F, 4.5F);
        pb.quadTo(3.5F, 3.5F, 4.5F, 3.5F);
        pb.lineTo(14.0F, 3.5F);
        pb.quadTo(15.0F, 3.5F, 15.0F, 4.5F);
        pb.lineTo(15.0F, 5.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::PackagePlus: {
        SkPathBuilder pb;
        pb.moveTo(16.0F, 16.0F);
        pb.lineTo(22.0F, 16.0F);
        pb.moveTo(19.0F, 13.0F);
        pb.lineTo(19.0F, 19.0F);
        pb.moveTo(20.0F, 10.5F);
        pb.lineTo(20.0F, 8.0F);
        pb.quadTo(20.0F, 6.8F, 19.0F, 6.2F);
        pb.lineTo(13.0F, 2.8F);
        pb.quadTo(12.0F, 2.2F, 11.0F, 2.8F);
        pb.lineTo(5.0F, 6.2F);
        pb.quadTo(4.0F, 6.8F, 4.0F, 8.0F);
        pb.lineTo(4.0F, 16.0F);
        pb.quadTo(4.0F, 17.2F, 5.0F, 17.8F);
        pb.lineTo(11.0F, 21.2F);
        pb.quadTo(12.0F, 21.8F, 13.0F, 21.2F);
        pb.lineTo(14.5F, 20.3F);
        pb.moveTo(4.5F, 7.2F);
        pb.lineTo(12.0F, 11.5F);
        pb.lineTo(19.5F, 7.2F);
        pb.moveTo(12.0F, 11.5F);
        pb.lineTo(12.0F, 21.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Tag: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 3.0F);
        pb.lineTo(4.5F, 3.0F);
        pb.quadTo(3.0F, 3.0F, 3.0F, 4.5F);
        pb.lineTo(3.0F, 12.0F);
        pb.lineTo(12.0F, 21.0F);
        pb.quadTo(13.0F, 22.0F, 14.0F, 21.0F);
        pb.lineTo(21.0F, 14.0F);
        pb.quadTo(22.0F, 13.0F, 21.0F, 12.0F);
        pb.close();
        canvas->drawPath(pb.detach(), stroke);
        canvas->drawCircle(7.5F, 7.5F, 1.2F, stroke);
        break;
    }
    case IconId::Plus: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 5.0F);
        pb.lineTo(12.0F, 19.0F);
        pb.moveTo(5.0F, 12.0F);
        pb.lineTo(19.0F, 12.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::SpeedLimit: {
        SkPathBuilder pb;
        pb.addArc(SkRect::MakeXYWH(3.5F, 4.5F, 17.0F, 17.0F), 155.0F, 230.0F);
        pb.moveTo(12.0F, 13.5F);
        pb.lineTo(16.5F, 9.0F);
        canvas->drawPath(pb.detach(), stroke);
        canvas->drawCircle(12.0F, 13.5F, 1.5F, stroke);
        break;
    }
    case IconId::Info: {
        canvas->drawCircle(12.0F, 12.0F, 9.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(12.0F, 16.0F);
        pb.lineTo(12.0F, 11.5F);
        canvas->drawPath(pb.detach(), stroke);
        canvas->drawCircle(12.0F, 8.0F, 0.9F, MakeFillPaint(color));
        break;
    }
    case IconId::Globe: {
        canvas->drawCircle(12.0F, 12.0F, 9.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(3.5F, 12.0F);
        pb.lineTo(20.5F, 12.0F);
        pb.moveTo(5.0F, 7.5F);
        pb.lineTo(19.0F, 7.5F);
        pb.moveTo(5.0F, 16.5F);
        pb.lineTo(19.0F, 16.5F);
        pb.addOval(SkRect::MakeXYWH(8.0F, 3.0F, 8.0F, 18.0F));
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Users: {
        canvas->drawCircle(9.0F, 8.0F, 3.2F, stroke);
        canvas->drawCircle(16.0F, 9.0F, 2.5F, stroke);
        SkPathBuilder pb;
        pb.moveTo(3.5F, 19.5F);
        pb.quadTo(3.5F, 14.5F, 9.0F, 14.5F);
        pb.quadTo(14.5F, 14.5F, 14.5F, 19.5F);
        pb.moveTo(15.5F, 14.8F);
        pb.quadTo(20.5F, 14.8F, 20.5F, 19.5F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::FileText: {
        SkPathBuilder pb;
        pb.moveTo(14.0F, 2.5F);
        pb.lineTo(6.0F, 2.5F);
        pb.lineTo(6.0F, 21.5F);
        pb.lineTo(18.0F, 21.5F);
        pb.lineTo(18.0F, 6.5F);
        pb.close();
        pb.moveTo(14.0F, 2.5F);
        pb.lineTo(14.0F, 6.5F);
        pb.lineTo(18.0F, 6.5F);
        pb.moveTo(9.0F, 11.5F);
        pb.lineTo(15.0F, 11.5F);
        pb.moveTo(9.0F, 15.5F);
        pb.lineTo(15.0F, 15.5F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::BarChart: {
        SkPathBuilder pb;
        pb.moveTo(3.5F, 20.0F);
        pb.lineTo(20.5F, 20.0F);
        pb.moveTo(7.0F, 20.0F);
        pb.lineTo(7.0F, 13.0F);
        pb.moveTo(12.0F, 20.0F);
        pb.lineTo(12.0F, 6.0F);
        pb.moveTo(17.0F, 20.0F);
        pb.lineTo(17.0F, 10.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::ArrowUpDown: {
        SkPathBuilder pb;
        pb.moveTo(7.5F, 19.0F);
        pb.lineTo(7.5F, 5.0F);
        pb.moveTo(4.0F, 8.5F);
        pb.lineTo(7.5F, 5.0F);
        pb.lineTo(11.0F, 8.5F);
        pb.moveTo(16.5F, 5.0F);
        pb.lineTo(16.5F, 19.0F);
        pb.moveTo(13.0F, 15.5F);
        pb.lineTo(16.5F, 19.0F);
        pb.lineTo(20.0F, 15.5F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Shield: {
        SkPathBuilder pb;
        pb.moveTo(12.0F, 3.0F);
        pb.lineTo(19.5F, 6.0F);
        pb.lineTo(19.5F, 11.5F);
        pb.quadTo(19.5F, 17.5F, 12.0F, 21.0F);
        pb.quadTo(4.5F, 17.5F, 4.5F, 11.5F);
        pb.lineTo(4.5F, 6.0F);
        pb.close();
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::Clock: {
        canvas->drawCircle(12.0F, 12.0F, 9.0F, stroke);
        SkPathBuilder pb;
        pb.moveTo(12.0F, 7.0F);
        pb.lineTo(12.0F, 12.0F);
        pb.lineTo(15.5F, 14.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    case IconId::ChevronRight: {
        SkPathBuilder pb;
        pb.moveTo(9.0F, 6.0F);
        pb.lineTo(15.0F, 12.0F);
        pb.lineTo(9.0F, 18.0F);
        canvas->drawPath(pb.detach(), stroke);
        break;
    }
    }

    canvas->restore();
}

} // namespace harbour
