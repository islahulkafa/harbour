#pragma once

#include <cstdint>

namespace harbour {

struct ColorRgba {
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
    std::uint8_t a{255};

    [[nodiscard]] constexpr std::uint32_t ToArgb() const noexcept {
        return (static_cast<std::uint32_t>(a) << 24U) | (static_cast<std::uint32_t>(r) << 16U) |
               (static_cast<std::uint32_t>(g) << 8U) | static_cast<std::uint32_t>(b);
    }
};

struct ThemePalette {
    ColorRgba bg_sidebar;
    ColorRgba bg_canvas;
    ColorRgba bg_surface;
    ColorRgba bg_elevated;
    ColorRgba bg_selected;
    ColorRgba border_subtle;
    ColorRgba border_strong;
    ColorRgba text_primary;
    ColorRgba text_secondary;
    ColorRgba text_muted;
    ColorRgba accent_primary;
    ColorRgba text_on_accent;
    ColorRgba text_accent;
    ColorRgba text_warning;
    ColorRgba bg_destructive;
    ColorRgba progress_downloading;
    ColorRgba progress_seeding;
    ColorRgba progress_warning;
    ColorRgba progress_paused;
    ColorRgba progress_error;
    ColorRgba shadow_scrim;
    ColorRgba status_downloading;
    ColorRgba status_seeding;
    ColorRgba status_warning;
    ColorRgba status_paused;
    ColorRgba status_error;
    ColorRgba icon_blue;
    ColorRgba icon_green;
    ColorRgba icon_orange;
    ColorRgba icon_red;
    ColorRgba icon_purple;
    ColorRgba icon_teal;

    [[nodiscard]] static ThemePalette Dark() noexcept;
    [[nodiscard]] static ThemePalette Light() noexcept;
};

[[nodiscard]] double ContrastRatio(ColorRgba fg, ColorRgba bg) noexcept;

} // namespace harbour
