#include <gtest/gtest.h>

#include <array>
#include <cstddef>

#include "ui/animation.hpp"
#include "ui/table_model.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"
#include "ui/widget_state.hpp"
#include "ui/yoga_node.hpp"

TEST(UiThemeTest, MeetsWcagContrastForDarkAndLightPalettes) {
    for (const auto& palette : {harbour::ThemePalette::Dark(), harbour::ThemePalette::Light()}) {
        EXPECT_GE(harbour::ContrastRatio(palette.text_primary, palette.bg_canvas), 7.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_primary, palette.bg_surface), 7.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_secondary, palette.bg_surface), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.accent_primary), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.status_downloading, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_seeding, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_error, palette.bg_surface), 3.0);
    }
}

TEST(UiYogaLayoutTest, ComputesClassicFourZoneDesktopLayout) {
    harbour::YogaNode root;
    root.SetFlexDirection(YGFlexDirectionColumn);

    auto toolbar = std::make_unique<harbour::YogaNode>();
    toolbar->SetHeight(52.0F);
    auto* toolbar_ptr = root.AddChild(std::move(toolbar));

    auto body = std::make_unique<harbour::YogaNode>();
    body->SetFlexDirection(YGFlexDirectionRow);
    body->SetFlexGrow(1.0F);

    auto sidebar = std::make_unique<harbour::YogaNode>();
    sidebar->SetWidth(180.0F);
    auto* sidebar_ptr = body->AddChild(std::move(sidebar));

    auto content = std::make_unique<harbour::YogaNode>();
    content->SetFlexDirection(YGFlexDirectionColumn);
    content->SetFlexGrow(1.0F);

    auto table = std::make_unique<harbour::YogaNode>();
    table->SetFlexGrow(1.0F);
    auto* table_ptr = content->AddChild(std::move(table));

    auto inspector = std::make_unique<harbour::YogaNode>();
    inspector->SetHeight(240.0F);
    auto* inspector_ptr = content->AddChild(std::move(inspector));

    body->AddChild(std::move(content));
    root.AddChild(std::move(body));

    root.Calculate(1280.0F, 720.0F);
    EXPECT_FLOAT_EQ(toolbar_ptr->AbsoluteRect().h, 52.0F);
    EXPECT_FLOAT_EQ(toolbar_ptr->AbsoluteRect().w, 1280.0F);
    EXPECT_FLOAT_EQ(sidebar_ptr->AbsoluteRect().y, 52.0F);
    EXPECT_FLOAT_EQ(sidebar_ptr->AbsoluteRect().w, 180.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().x, 180.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().w, 1100.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().h, 720.0F - 52.0F - 240.0F);
    EXPECT_FLOAT_EQ(inspector_ptr->AbsoluteRect().y, 720.0F - 240.0F);
}

TEST(UiTableModelTest, ComputesVisibleRowsAndColumnHitTesting) {
    const auto vis = harbour::ComputeVisibleRows(100, 32.0F, 64.0F, 128.0F);
    EXPECT_EQ(vis.first, 2U);
    EXPECT_EQ(vis.last_exclusive, 6U);

    const auto vis_partial = harbour::ComputeVisibleRows(100, 32.0F, 65.0F, 128.0F);
    EXPECT_EQ(vis_partial.first, 2U);
    EXPECT_EQ(vis_partial.last_exclusive, 7U);

    const std::array<float, 3> widths{200.0F, 100.0F, 80.0F};
    EXPECT_EQ(harbour::HitTestColumnHeader(10.0F, widths), 0U);
    EXPECT_EQ(harbour::HitTestColumnHeader(250.0F, widths), 1U);
    EXPECT_EQ(harbour::HitTestColumnHeader(350.0F, widths), 2U);
    EXPECT_FALSE(harbour::HitTestColumnHeader(420.0F, widths).has_value());
}

TEST(UiWidgetStateTest, TextInputEditingSelectionAndClipboardFlow) {
    harbour::TextInputState input;
    input.Focus();
    input.InsertText("magnet:?xt=");
    EXPECT_EQ(input.text, "magnet:?xt=");
    EXPECT_EQ(input.cursor, 11U);

    input.MoveLeft(false);
    input.Backspace();
    EXPECT_EQ(input.text, "magnet:?x=");
    input.InsertChar('t');
    EXPECT_EQ(input.text, "magnet:?xt=");

    input.SelectAll();
    EXPECT_TRUE(input.HasSelection());
    EXPECT_EQ(input.SelectedText(), "magnet:?xt=");
    input.InsertText("harbour");
    EXPECT_EQ(input.text, "harbour");
    EXPECT_FALSE(input.HasSelection());
}

TEST(UiWidgetStateTest, ScrollStateAndSplitPaneBoundsClampCleanly) {
    harbour::ScrollState scroll;
    scroll.SetBounds(1000.0F, 250.0F);
    scroll.ScrollBy(200.0F);
    EXPECT_FLOAT_EQ(scroll.offset_y, 200.0F);
    scroll.ScrollBy(900.0F);
    EXPECT_FLOAT_EQ(scroll.offset_y, 750.0F);
    scroll.ScrollBy(-1000.0F);
    EXPECT_FLOAT_EQ(scroll.offset_y, 0.0F);

    const auto thumb = scroll.ScrollbarThumbRect(harbour::UiRect{0.0F, 0.0F, 8.0F, 250.0F});
    EXPECT_GT(thumb.h, 0.0F);

    harbour::SplitPaneState split;
    split.bottom_height = 200.0F;
    split.BeginDrag(500.0F);
    split.UpdateDrag(420.0F, 600.0F);
    EXPECT_FLOAT_EQ(split.bottom_height, 280.0F);
    split.UpdateDrag(-500.0F, 600.0F);
    EXPECT_LE(split.bottom_height, 460.0F);
    split.EndDrag();
}

TEST(UiWidgetStateTest, FormatsBytesSpeedAndEtaCleanly) {
    EXPECT_EQ(harbour::FormatBytes(512), "512 B");
    EXPECT_EQ(harbour::FormatBytes(1024ULL * 1024ULL), "1.00 MiB");
    EXPECT_EQ(harbour::FormatSpeed(0), "0 B/s");
    EXPECT_EQ(harbour::FormatSpeed(2048), "2.00 KiB/s");
    EXPECT_EQ(harbour::FormatEta(0), "--");
    EXPECT_EQ(harbour::FormatEta(125), "2m 05s");
    EXPECT_EQ(harbour::FormatEta(3660), "1h 01m");
}

TEST(UiTableModelTest, ComputesResponsiveColumnWidthsWithoutOverflow) {
    const auto wide = harbour::ComputeTableColumnWidths(1080.0F);
    float wide_sum = 0.0F;
    for (float w : wide) {
        wide_sum += w;
    }
    EXPECT_LE(wide_sum, 1080.0F + 0.01F);
    EXPECT_GE(wide[0], 200.0F);

    const auto narrow = harbour::ComputeTableColumnWidths(600.0F);
    float narrow_sum = 0.0F;
    for (float w : narrow) {
        narrow_sum += w;
    }
    EXPECT_LE(narrow_sum, 600.0F + 0.01F);
    EXPECT_GE(narrow[0], 140.0F);
}

TEST(UiTableModelTest, ResizesColumnsAndRespectsHiddenColumnMask) {
    std::array<float, 9> custom{};
    std::array<bool, 9> visible{false, true, true, true, true, true, false, false, false};
    const auto base = harbour::ComputeTableColumnWidths(900.0F, custom, visible);
    EXPECT_GT(base[0], 120.0F);
    EXPECT_FLOAT_EQ(base[6], 0.0F);
    EXPECT_FLOAT_EQ(base[7], 0.0F);
    EXPECT_FLOAT_EQ(base[8], 0.0F);

    const auto div0 = harbour::HitTestColumnDivider(base[0], base);
    ASSERT_TRUE(div0.has_value());
    EXPECT_EQ(*div0, 0U);
    EXPECT_FALSE(harbour::HitTestColumnDivider(base[0] + 20.0F, base).has_value());

    harbour::ResizeTableColumn(custom, base, 0U, 280.0F, 900.0F);
    const auto resized = harbour::ComputeTableColumnWidths(900.0F, custom, visible);
    EXPECT_NEAR(resized[0], 280.0F, 0.5F);
    EXPECT_LT(resized[1], base[1]);
    float sum = 0.0F;
    for (float w : resized) {
        sum += w;
    }
    EXPECT_LE(sum, 900.0F + 0.01F);
}

TEST(UiStateTest, RoundTripsWindowAndTablePersistence) {
    const auto path = std::filesystem::temp_directory_path() / "harbour_ui_state_test.dat";
    std::filesystem::remove(path);

    harbour::UiState orig;
    orig.has_window_rect = true;
    orig.window_x = 140;
    orig.window_y = 90;
    orig.window_w = 1440;
    orig.window_h = 900;
    orig.window_maximized = true;
    orig.split_bottom_height = 280.0F;
    orig.sort_column = 4U;
    orig.sort_ascending = false;
    orig.custom_col_widths = {260.0F, 92.0F, 140.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    orig.visible_cols = {true, true, true, true, true, true, false, true, false};

    ASSERT_TRUE(harbour::SaveUiStateAtomic(path, orig).has_value());
    const auto loaded = harbour::LoadUiState(path);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_TRUE(loaded->has_window_rect);
    EXPECT_EQ(loaded->window_x, 140);
    EXPECT_EQ(loaded->window_y, 90);
    EXPECT_EQ(loaded->window_w, 1440);
    EXPECT_EQ(loaded->window_h, 900);
    EXPECT_TRUE(loaded->window_maximized);
    EXPECT_FLOAT_EQ(loaded->split_bottom_height, 280.0F);
    EXPECT_EQ(loaded->sort_column, 4U);
    EXPECT_FALSE(loaded->sort_ascending);
    EXPECT_FLOAT_EQ(loaded->custom_col_widths[0], 260.0F);
    EXPECT_FALSE(loaded->visible_cols[6]);
    EXPECT_FALSE(loaded->visible_cols[8]);

    std::filesystem::remove(path);
}

TEST(UiAnimationTest, ExponentialEaseOutConvergesWithoutOvershoot) {
    harbour::AnimatedFloat anim{0.0F, 0.0F, harbour::AnimTiming::kGlideLambda, 0.25F, false};
    anim.SetTarget(100.0F);
    EXPECT_FLOAT_EQ(anim.current, 100.0F);
    EXPECT_FALSE(anim.IsActive());

    anim.SetTarget(200.0F);
    EXPECT_TRUE(anim.IsActive());

    float prev = anim.current;
    for (int frame = 0; frame < 6; ++frame) {
        anim.Step(0.016F, true);
        EXPECT_GE(anim.current, prev);
        EXPECT_LE(anim.current, 200.0F);
        prev = anim.current;
    }

    // Mid-flight reversal
    anim.SetTarget(50.0F);
    for (int frame = 0; frame < 40; ++frame) {
        if (!anim.Step(0.016F, true)) {
            break;
        }
        EXPECT_GE(anim.current, 50.0F);
    }
    EXPECT_FLOAT_EQ(anim.current, 50.0F);
    EXPECT_FALSE(anim.IsActive());
}

TEST(UiAnimationTest, ReducedMotionSnapsImmediately) {
    harbour::AnimatedFloat anim{};
    anim.Snap(0.0F);
    anim.SetTarget(1.0F);
    EXPECT_TRUE(anim.IsActive());
    EXPECT_FALSE(anim.Step(0.016F, false));
    EXPECT_FLOAT_EQ(anim.current, 1.0F);
    EXPECT_FALSE(anim.IsActive());
}

TEST(UiAnimationTest, SmoothScrollConvergesAndClampsToBounds) {
    harbour::ScrollState scroll;
    scroll.SetBounds(1000.0F, 250.0F);
    scroll.SmoothScrollBy(240.0F, true);
    EXPECT_FLOAT_EQ(scroll.target_offset_y, 240.0F);
    EXPECT_TRUE(scroll.IsAnimating());

    for (int frame = 0; frame < 40; ++frame) {
        if (!scroll.StepAnimation(0.016F, true)) {
            break;
        }
    }
    EXPECT_FLOAT_EQ(scroll.offset_y, 240.0F);
    EXPECT_FALSE(scroll.IsAnimating());

    scroll.SmoothScrollBy(5000.0F, true);
    EXPECT_FLOAT_EQ(scroll.target_offset_y, 750.0F);
}
