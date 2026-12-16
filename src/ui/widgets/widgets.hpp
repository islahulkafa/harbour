#pragma once

#include "ui/layout/animation.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/layout/yoga_node.hpp"
#include "ui/widgets/icons.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFont.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harbour {

enum class TextAlign { Left, Center, Right };

struct DialogFonts {
    const SkFont& header;
    const SkFont& body;
    const SkFont& small;
};

[[nodiscard]] inline SkColor ToSkColor(ColorRgba c, std::uint8_t override_alpha = 255) noexcept {
    const std::uint8_t a =
        override_alpha == 255 ? c.a : static_cast<std::uint8_t>((c.a * override_alpha) / 255);
    return SkColorSetARGB(a, c.r, c.g, c.b);
}

[[nodiscard]] inline SkRect ToSkRect(UiRect r) noexcept {
    return SkRect::MakeXYWH(r.x, r.y, r.w, r.h);
}

[[nodiscard]] std::string EllipsizeText(std::string_view text, const SkFont& font, float max_width);

void DrawTextBox(SkCanvas* canvas, std::string_view text, const SkFont& font, ColorRgba color,
                 SkRect rect, TextAlign align = TextAlign::Left, bool ellipsize = true);

void DrawToolbarButton(SkCanvas* canvas, SkRect rect, std::string_view label, const SkFont& font,
                       const ThemePalette& palette, bool hovered, bool active, bool enabled,
                       bool primary = false, bool destructive = false);

void DrawIconButton(SkCanvas* canvas, SkRect rect, IconId icon, const ThemePalette& palette,
                    bool hovered, bool active, bool enabled, bool primary = false,
                    float hover_t = -1.0F, std::optional<ColorRgba> icon_color = std::nullopt);

void DrawGroupBox(SkCanvas* canvas, SkRect rect, std::string_view title, const SkFont& font,
                  const ThemePalette& palette);

void DrawClassicTabButton(SkCanvas* canvas, SkRect rect, std::string_view label, IconId icon,
                          ColorRgba icon_color, const SkFont& font, const ThemePalette& palette,
                          bool active, bool hovered, bool bottom_attached = false);

void DrawTooltip(SkCanvas* canvas, SkRect anchor_rect, float window_w, float window_h,
                 std::string_view text, const SkFont& font, const ThemePalette& palette,
                 float opacity = 1.0F);

void DrawDropdownTrigger(SkCanvas* canvas, SkRect rect, std::string_view selected_label,
                         const SkFont& font, const ThemePalette& palette, bool hovered, bool open,
                         bool enabled = true);

void DrawDropdownPopup(SkCanvas* canvas, const DropdownState& state, float mouse_x, float mouse_y,
                       const SkFont& font, const ThemePalette& palette, int highlighted_index = -1);

[[nodiscard]] inline SkRect SearchInputClearRect(SkRect rect) noexcept {
    return ToSkRect(
        ComputeSearchClearRect(UiRect{rect.left(), rect.top(), rect.width(), rect.height()}));
}

[[nodiscard]] SkRect TextInputInnerRect(SkRect rect, const TextInputState& input,
                                        bool leading_search_icon = false,
                                        bool enabled = true) noexcept;

[[nodiscard]] std::size_t HitTestTextInputByte(std::string_view text, const SkFont& font,
                                               float local_x) noexcept;

[[nodiscard]] bool HandleTextInputMouseDown(TextInputState& input, SkRect rect, const SkFont& font,
                                            float x, float y, bool leading_search_icon = false,
                                            bool enabled = true, bool shift = false) noexcept;

[[nodiscard]] bool HandleTextInputMouseMove(TextInputState& input, SkRect rect, const SkFont& font,
                                            float x, bool leading_search_icon = false,
                                            bool enabled = true) noexcept;

void DrawSearchInput(SkCanvas* canvas, SkRect rect, TextInputState& input, const SkFont& font,
                     const ThemePalette& palette, bool show_cursor,
                     bool leading_search_icon = false, bool enabled = true,
                     bool clear_hovered = false);

[[nodiscard]] float DrawKeycap(SkCanvas* canvas, float x, float y, std::string_view label,
                               const SkFont& font, const ThemePalette& palette);

void DrawDialogFooter(SkCanvas* canvas, SkRect content, float footer_y,
                      const ThemePalette& palette);

void DrawClassicDialogFooter(SkCanvas* canvas, float win_w, float win_h,
                             const ThemePalette& palette, std::string_view error_text = {},
                             const SkFont* error_font = nullptr, float error_max_x = 0.0F);

void DrawInsetListFrame(SkCanvas* canvas, SkRect rect, const ThemePalette& palette);

void DrawTreeViewBranches(SkCanvas* canvas, float base_x, float row_y, float row_h,
                          std::uint16_t depth, std::uint32_t branch_mask, bool is_last_sibling,
                          bool is_folder, bool expanded, const ThemePalette& palette);

void DrawHarbourLogo(SkCanvas* canvas, SkRect rect, const ThemePalette& palette);

void DrawTabBar(SkCanvas* canvas, SkRect rect, std::span<const std::string_view> labels,
                std::size_t active_tab, std::optional<std::size_t> hovered_tab, const SkFont& font,
                const ThemePalette& palette, std::optional<float> active_indicator_x = std::nullopt,
                std::span<const float> hover_alphas = {});

[[nodiscard]] float TabBarActiveIndicatorX(SkRect rect, std::size_t tab_count,
                                           std::size_t active_tab) noexcept;

[[nodiscard]] std::optional<std::size_t> HitTestTabBar(SkRect rect, std::size_t tab_count, float x,
                                                       float y) noexcept;

void DrawCheckbox(SkCanvas* canvas, SkRect rect, bool checked, std::string_view label,
                  const SkFont& font, const ThemePalette& palette, float check_t = -1.0F,
                  bool indeterminate = false, bool on_selected = false);

void DrawProgressBar(SkCanvas* canvas, SkRect rect, double progress, ColorRgba fill_color,
                     const SkFont& font, const ThemePalette& palette, bool show_label = true);

void DrawSplitHandle(SkCanvas* canvas, SkRect rect, bool hovered_or_dragging,
                     const ThemePalette& palette);

void DrawScrollbar(SkCanvas* canvas, SkRect container_rect, const ScrollState& scroll,
                   float mouse_x, float mouse_y, const ThemePalette& palette);

struct ContextMenuItem {
    std::string label;
    int action{0};
    bool is_separator{false};
    bool checkable{false};
    bool checked{false};
    bool destructive{false};
    bool enabled{true};
    std::optional<IconId> icon;
    SkRect rect{};
    AnimatedFloat check_anim{};

    [[nodiscard]] static ContextMenuItem Separator() {
        ContextMenuItem item;
        item.is_separator = true;
        return item;
    }

    [[nodiscard]] static ContextMenuItem Action(std::string text, int cmd,
                                                std::optional<IconId> ic = std::nullopt,
                                                bool is_destructive = false) {
        ContextMenuItem item;
        item.label = std::move(text);
        item.action = cmd;
        item.icon = ic;
        item.destructive = is_destructive;
        return item;
    }

    [[nodiscard]] static ContextMenuItem Check(std::string text, int cmd, bool is_checked) {
        ContextMenuItem item;
        item.label = std::move(text);
        item.action = cmd;
        item.checkable = true;
        item.checked = is_checked;
        item.check_anim.Snap(is_checked ? 1.0F : 0.0F);
        return item;
    }
};

void LayoutContextMenu(std::vector<ContextMenuItem>& items, SkRect& out_menu_rect, float anchor_x,
                       float anchor_y, float viewport_w, float viewport_h, const SkFont& font,
                       float min_width = 200.0F, float* out_content_h = nullptr);

void DrawContextMenu(SkCanvas* canvas, SkRect menu_rect, std::span<const ContextMenuItem> items,
                     float mouse_x, float mouse_y, const SkFont& font, const ThemePalette& palette,
                     float reveal_t = 1.0F, float scroll_y = 0.0F, float content_h = 0.0F,
                     int highlighted_index = -1);

} // namespace harbour
