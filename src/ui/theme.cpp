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
        .bg_sidebar = {14, 15, 18, 255},
        .bg_canvas = {19, 20, 24, 255},
        .bg_surface = {25, 26, 31, 255},
        .bg_elevated = {34, 36, 43, 255},
        .bg_selected = {34, 44, 62, 255},
        .border_subtle = {237, 238, 241, 22},
        .border_strong = {237, 238, 241, 44},
        .text_primary = {237, 238, 241, 255},
        .text_secondary = {166, 170, 180, 255},
        .text_muted = {134, 140, 152, 255},
        .accent_primary = {37, 99, 235, 255},
        .text_on_accent = {255, 255, 255, 255},
        .status_downloading = {79, 143, 247, 255},
        .status_seeding = {74, 201, 134, 255},
        .status_warning = {229, 168, 56, 255},
        .status_paused = {142, 146, 156, 255},
        .status_error = {239, 102, 102, 255}
    };
}

ThemePalette ThemePalette::Light() noexcept {
    return ThemePalette{
        .bg_sidebar = {241, 243, 246, 255},
        .bg_canvas = {247, 248, 250, 255},
        .bg_surface = {255, 255, 255, 255},
        .bg_elevated = {236, 238, 242, 255},
        .bg_selected = {226, 235, 251, 255},
        .border_subtle = {20, 22, 27, 22},
        .border_strong = {20, 22, 27, 44},
        .text_primary = {20, 22, 27, 255},
        .text_secondary = {82, 87, 98, 255},
        .text_muted = {104, 110, 122, 255},
        .accent_primary = {37, 99, 235, 255},
        .text_on_accent = {255, 255, 255, 255},
        .status_downloading = {37, 99, 235, 255},
        .status_seeding = {22, 132, 74, 255},
        .status_warning = {180, 118, 12, 255},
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
