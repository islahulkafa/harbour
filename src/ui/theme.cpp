#include "ui/theme.hpp"

#include <algorithm>
#include <cmath>

namespace harbour {

namespace {

[[nodiscard]] double RelativeLuminance(ColorRgba c) noexcept {
    auto linearize = [](std::uint8_t channel) -> double {
        const double s = static_cast<double>(channel) / 255.0;
        return s <= 0.04045 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linearize(c.r) + 0.7152 * linearize(c.g) + 0.0722 * linearize(c.b);
}

} // namespace

ThemePalette ThemePalette::Dark() noexcept {
    return ThemePalette{
        .bg_canvas = {18, 18, 21, 255},
        .bg_surface = {25, 26, 30, 255},
        .bg_elevated = {35, 36, 42, 255},
        .bg_selected = {34, 44, 62, 255},
        .border_subtle = {46, 48, 56, 255},
        .text_primary = {236, 237, 240, 255},
        .text_secondary = {161, 165, 175, 255},
        .accent_primary = {37, 99, 235, 255},
        .text_on_accent = {255, 255, 255, 255},
        .status_downloading = {79, 143, 247, 255},
        .status_seeding = {74, 201, 134, 255},
        .status_paused = {142, 146, 156, 255},
        .status_error = {239, 102, 102, 255}
    };
}

ThemePalette ThemePalette::Light() noexcept {
    return ThemePalette{
        .bg_canvas = {245, 246, 248, 255},
        .bg_surface = {255, 255, 255, 255},
        .bg_elevated = {236, 238, 242, 255},
        .bg_selected = {226, 235, 251, 255},
        .border_subtle = {214, 217, 224, 255},
        .text_primary = {20, 22, 27, 255},
        .text_secondary = {82, 87, 98, 255},
        .accent_primary = {37, 99, 235, 255},
        .text_on_accent = {255, 255, 255, 255},
        .status_downloading = {37, 99, 235, 255},
        .status_seeding = {22, 132, 74, 255},
        .status_paused = {96, 101, 112, 255},
        .status_error = {204, 51, 51, 255}
    };
}

double ContrastRatio(ColorRgba fg, ColorRgba bg) noexcept {
    const double l1 = RelativeLuminance(fg);
    const double l2 = RelativeLuminance(bg);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

} // namespace harbour
