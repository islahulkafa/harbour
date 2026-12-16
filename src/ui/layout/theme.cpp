#include "ui/layout/theme.hpp"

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
    return ThemePalette{.bg_sidebar = {24, 26, 30, 255},
                        .bg_canvas = {24, 26, 30, 255},
                        .bg_surface = {36, 39, 45, 255},
                        .bg_elevated = {50, 54, 62, 255},
                        .bg_selected = {36, 108, 208, 255},
                        .border_subtle = {56, 60, 68, 255},
                        .border_strong = {76, 82, 92, 255},
                        .text_primary = {236, 238, 242, 255},
                        .text_secondary = {174, 178, 188, 255},
                        .text_muted = {154, 160, 172, 255},
                        .accent_primary = {42, 114, 218, 255},
                        .text_on_accent = {255, 255, 255, 255},
                        .text_accent = {108, 174, 255, 255},
                        .text_warning = {236, 178, 68, 255},
                        .bg_destructive = {184, 45, 45, 255},
                        .progress_downloading = {30, 128, 52, 255},
                        .progress_seeding = {36, 108, 208, 255},
                        .progress_warning = {154, 92, 8, 255},
                        .progress_paused = {90, 96, 106, 255},
                        .progress_error = {184, 45, 45, 255},
                        .shadow_scrim = {0, 0, 0, 72},
                        .status_downloading = {86, 204, 102, 255},
                        .status_seeding = {98, 168, 250, 255},
                        .status_warning = {232, 170, 58, 255},
                        .status_paused = {148, 154, 164, 255},
                        .status_error = {242, 102, 102, 255},
                        .icon_blue = {90, 164, 250, 255},
                        .icon_green = {86, 204, 102, 255},
                        .icon_orange = {240, 166, 56, 255},
                        .icon_red = {242, 96, 96, 255},
                        .icon_purple = {168, 128, 244, 255},
                        .icon_teal = {64, 194, 198, 255}};
}

ThemePalette ThemePalette::Light() noexcept {
    return ThemePalette{.bg_sidebar = {244, 245, 247, 255},
                        .bg_canvas = {255, 255, 255, 255},
                        .bg_surface = {240, 240, 240, 255},
                        .bg_elevated = {218, 224, 232, 255},
                        .bg_selected = {32, 114, 214, 255},
                        .border_subtle = {196, 198, 202, 255},
                        .border_strong = {154, 158, 166, 255},
                        .text_primary = {24, 26, 30, 255},
                        .text_secondary = {74, 78, 88, 255},
                        .text_muted = {92, 97, 108, 255},
                        .accent_primary = {26, 110, 216, 255},
                        .text_on_accent = {255, 255, 255, 255},
                        .text_accent = {21, 91, 181, 255},
                        .text_warning = {148, 82, 0, 255},
                        .bg_destructive = {196, 38, 38, 255},
                        .progress_downloading = {28, 122, 42, 255},
                        .progress_seeding = {26, 102, 204, 255},
                        .progress_warning = {154, 92, 8, 255},
                        .progress_paused = {96, 100, 110, 255},
                        .progress_error = {196, 38, 38, 255},
                        .shadow_scrim = {0, 0, 0, 36},
                        .status_downloading = {34, 128, 44, 255},
                        .status_seeding = {26, 102, 204, 255},
                        .status_warning = {176, 108, 10, 255},
                        .status_paused = {102, 106, 116, 255},
                        .status_error = {204, 42, 42, 255},
                        .icon_blue = {26, 110, 216, 255},
                        .icon_green = {36, 146, 52, 255},
                        .icon_orange = {214, 122, 16, 255},
                        .icon_red = {212, 46, 46, 255},
                        .icon_purple = {122, 72, 204, 255},
                        .icon_teal = {16, 138, 144, 255}};
}

double ContrastRatio(ColorRgba fg, ColorRgba bg) noexcept {
    const double l1 = RelativeLuminance(fg);
    const double l2 = RelativeLuminance(bg);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

} // namespace harbour
