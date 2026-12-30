#include <gtest/gtest.h>

#include <array>
#include <cstddef>

#include "bencode/bencode.hpp"
#include "session/settings.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/desktop_helpers.hpp"
#include "ui/layout/file_tree.hpp"
#include "ui/layout/ipc_codec.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
#include "ui/layout/update_checker.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/layout/yoga_node.hpp"

TEST(UiThemeTest, MeetsWcagContrastForDarkAndLightPalettes) {
    for (const auto& palette : {harbour::ThemePalette::Dark(), harbour::ThemePalette::Light()}) {
        EXPECT_GE(harbour::ContrastRatio(palette.text_primary, palette.bg_sidebar), 7.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_primary, palette.bg_canvas), 7.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_primary, palette.bg_surface), 7.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_secondary, palette.bg_surface), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_muted, palette.bg_surface), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_muted, palette.bg_sidebar), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.accent_primary), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.bg_selected), 4.5);
        EXPECT_NE(palette.icon_blue.a, 0);
        EXPECT_NE(palette.icon_green.a, 0);
        EXPECT_NE(palette.icon_orange.a, 0);
        EXPECT_NE(palette.icon_red.a, 0);
        EXPECT_NE(palette.icon_purple.a, 0);
        EXPECT_NE(palette.icon_teal.a, 0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_downloading, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_seeding, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_warning, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.status_error, palette.bg_surface), 3.0);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.bg_destructive), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.progress_downloading),
                  4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.progress_seeding), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.progress_warning), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.progress_paused), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_on_accent, palette.progress_error), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_muted, palette.bg_elevated), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_accent, palette.bg_surface), 4.5);
        EXPECT_GE(harbour::ContrastRatio(palette.text_warning, palette.bg_surface), 4.5);
    }
    const auto light = harbour::ThemePalette::Light();
    EXPECT_NE(light.bg_sidebar.ToArgb(), light.bg_canvas.ToArgb());
    EXPECT_GE(harbour::ContrastRatio(light.bg_elevated, light.bg_surface), 1.15);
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
    EXPECT_GE(wide[1], 200.0F);

    const auto narrow = harbour::ComputeTableColumnWidths(600.0F);
    float narrow_sum = 0.0F;
    for (float w : narrow) {
        narrow_sum += w;
    }
    EXPECT_LE(narrow_sum, 600.0F + 0.01F);
    EXPECT_GE(narrow[1], 140.0F);
}

TEST(UiTableModelTest, ResizesColumnsAndRespectsHiddenColumnMask) {
    std::array<float, harbour::kTableColumnCount> custom{};
    std::array<bool, harbour::kTableColumnCount> visible{false, false, true, true,
                                                         true,  true,  true};
    const auto base = harbour::ComputeTableColumnWidths(900.0F, custom, visible);
    EXPECT_GT(base[1], 120.0F);
    EXPECT_FLOAT_EQ(base[0], 0.0F);
    EXPECT_FLOAT_EQ(base[7], 0.0F);
    EXPECT_FLOAT_EQ(base[8], 0.0F);
    EXPECT_FLOAT_EQ(base[9], 0.0F);
    EXPECT_FLOAT_EQ(base[10], 0.0F);
    EXPECT_FLOAT_EQ(base[11], 0.0F);

    const auto div1 = harbour::HitTestColumnDivider(base[1], base);
    ASSERT_TRUE(div1.has_value());
    EXPECT_EQ(*div1, 1U);
    EXPECT_FALSE(harbour::HitTestColumnDivider(base[1] + 20.0F, base).has_value());

    harbour::ResizeTableColumn(custom, base, 1U, 280.0F, 900.0F);
    const auto resized = harbour::ComputeTableColumnWidths(900.0F, custom, visible);
    EXPECT_NEAR(resized[1], 280.0F, 0.5F);
    EXPECT_LT(resized[2], base[2]);
    float sum = 0.0F;
    for (float w : resized) {
        sum += w;
    }
    EXPECT_LE(sum, 900.0F + 0.01F);
}

TEST(UiTableModelTest, DropsOptionalColumnsBeforeLegacyColumns) {
    harbour::UiState state;
    ASSERT_EQ(state.visible_cols.size(), 17U);
    const auto defaults = state.visible_cols;
    state.visible_cols.fill(true);
    const auto wide =
        harbour::ComputeTableColumnWidths(2200.0F, state.custom_col_widths, state.visible_cols);
    const auto narrow =
        harbour::ComputeTableColumnWidths(1080.0F, state.custom_col_widths, state.visible_cols);
    for (std::size_t i = 0; i < wide.size(); ++i) {
        EXPECT_EQ(defaults[i], i < 12U);
        EXPECT_GT(wide[i], 0.0F);
        EXPECT_EQ(narrow[i] > 0.0F, i < 12U);
    }
    EXPECT_EQ(harbour::HitTestColumnHeader(2199.0F, wide), 16U);
}

TEST(UiStateTest, MigratesLegacyColumnPreferences) {
    harbour::BencodeList widths;
    harbour::BencodeList visible;
    for (std::int64_t i = 0; i < 12; ++i) {
        widths.emplace_back(100 + i);
        visible.emplace_back(i % 2);
    }
    harbour::BencodeDict legacy;
    legacy.emplace("custom_col_widths", harbour::BencodeValue{std::move(widths)});
    legacy.emplace("visible_cols", harbour::BencodeValue{std::move(visible)});
    legacy.emplace("sort_column", harbour::BencodeValue{std::int64_t{99}});
    const auto state =
        harbour::DecodeUiState(harbour::EncodeBencode(harbour::BencodeValue{std::move(legacy)}));
    ASSERT_TRUE(state.has_value());
    ASSERT_EQ(state->visible_cols.size(), 17U);
    EXPECT_EQ(state->sort_column, 16U);
    for (std::size_t i = 0; i < state->visible_cols.size(); ++i) {
        EXPECT_EQ(state->visible_cols[i], i < 12U && i % 2U != 0U);
        EXPECT_FLOAT_EQ(state->custom_col_widths[i], i < 12U ? static_cast<float>(100U + i) : 0.0F);
    }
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
    orig.inspector_open = false;
    orig.sidebar_visible = false;
    orig.sort_column = 4U;
    orig.sort_ascending = false;
    orig.custom_col_widths = {44.0F, 260.0F, 92.0F, 140.0F, 0.0F, 0.0F,
                              0.0F,  0.0F,   0.0F,  0.0F,   0.0F, 96.0F};
    orig.visible_cols = {true, true, true, true, true, true, true, false, true, false, true, true};

    for (std::size_t i = 12; i < orig.visible_cols.size(); ++i) {
        orig.visible_cols[i] = true;
        orig.custom_col_widths[i] = 100.0F + static_cast<float>(i);
    }
    const auto decoded = harbour::DecodeUiState(harbour::EncodeUiState(orig));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->visible_cols, orig.visible_cols);
    EXPECT_EQ(decoded->custom_col_widths, orig.custom_col_widths);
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
    EXPECT_FALSE(loaded->inspector_open);
    EXPECT_FALSE(loaded->sidebar_visible);
    EXPECT_EQ(loaded->sort_column, 4U);
    EXPECT_FALSE(loaded->sort_ascending);
    EXPECT_FLOAT_EQ(loaded->custom_col_widths[1], 260.0F);
    EXPECT_FLOAT_EQ(loaded->custom_col_widths[11], 96.0F);
    EXPECT_FALSE(loaded->visible_cols[7]);
    EXPECT_FALSE(loaded->visible_cols[9]);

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

TEST(UiIpcCodecTest, RoundTripsEmptyAndSpecialCharacterArgs) {
    const std::vector<std::string> empty_args;
    EXPECT_TRUE(harbour::DecodeIpcArgs(harbour::EncodeIpcArgs(empty_args)).empty());

    const std::vector<std::string> args{
        "C:\\Downloads\\My Torrent (2026)\\file.torrent",
        "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&dn=Ubuntu%20ISO&tr=udp://a:1",
        "path/with/unicode_\xE2\x9C\x93"};
    const std::string encoded = harbour::EncodeIpcArgs(args);
    const auto decoded = harbour::DecodeIpcArgs(encoded);
    EXPECT_EQ(decoded, args);

    EXPECT_TRUE(
        harbour::DecodeIpcArgs(std::string_view(encoded).substr(0, encoded.size() - 3U)).empty());
}

TEST(UiIpcCodecTest, EncodesOnlyWholeArgumentsAndRejectsTrailingBytes) {
    const std::vector<std::string> args{"open", std::string(harbour::kMaxIpcPayloadBytes, 'a')};
    auto encoded = harbour::EncodeIpcArgs(args);
    EXPECT_EQ(encoded, std::string("\x01\0\0\0\x04\0\0\0open", 12));
    EXPECT_EQ(harbour::DecodeIpcArgs(encoded), (std::vector<std::string>{"open"}));
    encoded.push_back('\0');
    EXPECT_TRUE(harbour::DecodeIpcArgs(encoded).empty());
}

TEST(SettingsTest, RoundTripsThemeModeAndCloseToTrayAndLegacyDarkTheme) {
    harbour::SessionSettings cfg;
    cfg.theme_mode = harbour::ThemeMode::Light;
    cfg.dark_theme = false;
    cfg.close_to_tray = true;
    const auto bytes = harbour::EncodeSettings(cfg);
    const auto decoded = harbour::DecodeSettings(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->theme_mode, harbour::ThemeMode::Light);
    EXPECT_FALSE(decoded->dark_theme);
    EXPECT_TRUE(decoded->close_to_tray);

    // Legacy settings without theme_mode fall back to dark_theme
    harbour::BencodeDict legacy;
    legacy.emplace("dark_theme", harbour::BencodeValue{std::int64_t{0}});
    const auto legacy_bytes = harbour::EncodeBencode(harbour::BencodeValue{std::move(legacy)});
    const auto legacy_decoded = harbour::DecodeSettings(legacy_bytes);
    ASSERT_TRUE(legacy_decoded.has_value());
    EXPECT_EQ(legacy_decoded->theme_mode, harbour::ThemeMode::Light);
    EXPECT_FALSE(legacy_decoded->close_to_tray);
    EXPECT_EQ(legacy_decoded->transport_mode, harbour::TransportMode::PreferUtp);
    EXPECT_FALSE(legacy_decoded->proxy.enabled);
    EXPECT_TRUE(legacy_decoded->proxy.strict_leak_guard);
    EXPECT_FALSE(legacy_decoded->ip_filter.enabled);
}

TEST(SettingsTest, RoundTripsTransportProxyAndIpFilterSettings) {
    harbour::SessionSettings cfg;
    cfg.transport_mode = harbour::TransportMode::UtpOnly;
    cfg.proxy.enabled = true;
    cfg.proxy.host = "127.0.0.1";
    cfg.proxy.port = 9050;
    cfg.proxy.username = "tor";
    cfg.proxy.password = "pw";
    cfg.proxy.strict_leak_guard = false;
    cfg.ip_filter.enabled = true;
    cfg.ip_filter.file_path = "filters/block.p2p";
    cfg.ip_filter.filter_trackers = true;

    const auto bytes = harbour::EncodeSettings(cfg);
    const auto decoded = harbour::DecodeSettings(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->transport_mode, harbour::TransportMode::UtpOnly);
    EXPECT_EQ(decoded->proxy, cfg.proxy);
    EXPECT_EQ(decoded->ip_filter, cfg.ip_filter);
}

TEST(SettingsTest, RoundTripsCategoriesTagsAndQueueSettings) {
    harbour::SessionSettings cfg;
    cfg.seed_ratio_limit = 1.75;
    cfg.seed_time_limit_minutes = 90U;
    cfg.queue.enabled = true;
    cfg.queue.max_active_downloads = 2U;
    cfg.queue.max_active_seeds = 4U;
    cfg.queue.max_active_total = 5U;
    cfg.categories = {harbour::CategoryConfig{"Linux", "downloads/linux"},
                      harbour::CategoryConfig{"Media", {}}};
    cfg.tags = {"fast", "iso"};

    const auto bytes = harbour::EncodeSettings(cfg);
    const auto decoded = harbour::DecodeSettings(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_DOUBLE_EQ(decoded->seed_ratio_limit, 1.75);
    EXPECT_EQ(decoded->seed_time_limit_minutes, 90U);
    EXPECT_EQ(decoded->queue, cfg.queue);
    EXPECT_EQ(decoded->categories, cfg.categories);
    EXPECT_EQ(decoded->tags, cfg.tags);
}

TEST(SettingsTest, RoundTripsBannedIps) {
    harbour::SessionSettings cfg;
    cfg.banned_ips = {"10.0.0.5", "192.168.1.99"};
    const auto bytes = harbour::EncodeSettings(cfg);
    const auto decoded = harbour::DecodeSettings(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->banned_ips, cfg.banned_ips);
}

TEST(UiDropdownTest, PositionsBelowOrFlipsAboveAndHitTestsItems) {
    harbour::DropdownState dd;
    dd.options = {"Name", "Category", "Tracker", "Save Path"};

    harbour::LayoutDropdownPopup(dd, harbour::UiRect{200.0F, 40.0F, 92.0F, 28.0F}, 800.0F, 600.0F,
                                 24.0F, 110.0F);
    EXPECT_TRUE(dd.open);
    EXPECT_FLOAT_EQ(dd.popup_rect.y, 70.0F);
    EXPECT_FLOAT_EQ(dd.popup_rect.w, 110.0F);
    ASSERT_EQ(dd.item_rects.size(), 4U);

    const auto hit1 = dd.HitTestItem(210.0F, dd.item_rects[1].y + 10.0F);
    ASSERT_TRUE(hit1.has_value());
    EXPECT_EQ(*hit1, 1U);
    EXPECT_FALSE(dd.HitTestItem(10.0F, 10.0F).has_value());

    harbour::LayoutDropdownPopup(dd, harbour::UiRect{200.0F, 550.0F, 92.0F, 28.0F}, 800.0F, 600.0F,
                                 24.0F, 110.0F);
    EXPECT_TRUE(dd.open);
    EXPECT_LT(dd.popup_rect.y, 550.0F);

    dd.Close();
    EXPECT_FALSE(dd.open);
    EXPECT_TRUE(dd.item_rects.empty());
}

TEST(UiDialogMetricsTest, ComputesConsistentBodyAndFooterButtonRects) {
    const auto body = harbour::ComputeDialogBodyRect(560.0F, 450.0F);
    EXPECT_FLOAT_EQ(body.x, harbour::DialogMetrics::kMargin);
    EXPECT_FLOAT_EQ(body.y, harbour::DialogMetrics::kMargin);
    EXPECT_FLOAT_EQ(body.w, 560.0F - 2.0F * harbour::DialogMetrics::kMargin);
    EXPECT_FLOAT_EQ(body.h, 450.0F - harbour::DialogMetrics::kMargin -
                                harbour::DialogMetrics::kFooterH - 8.0F);

    const auto [cancel_btn, primary_btn] =
        harbour::ComputeDialogFooterButtons(560.0F, 450.0F, 92.0F, 88.0F);
    EXPECT_FLOAT_EQ(primary_btn.w, 92.0F);
    EXPECT_FLOAT_EQ(cancel_btn.w, 88.0F);
    EXPECT_FLOAT_EQ(primary_btn.h, harbour::DialogMetrics::kButtonH);
    EXPECT_FLOAT_EQ(primary_btn.x + primary_btn.w, 560.0F - harbour::DialogMetrics::kMargin);
    EXPECT_FLOAT_EQ(cancel_btn.x + cancel_btn.w + 8.0F, primary_btn.x);
}

TEST(UiDialogMetricsTest, CyclesTextInputFocusForwardAndBackward) {
    harbour::TextInputState a;
    harbour::TextInputState b;
    harbour::TextInputState c;
    a.SetText("alpha");
    b.SetText("beta");
    c.SetText("gamma");
    a.Focus(false);
    std::array<harbour::TextInputState*, 3> fields{&a, &b, &c};

    EXPECT_TRUE(harbour::CycleTextInputFocus(fields, false));
    EXPECT_FALSE(a.focused);
    EXPECT_TRUE(b.focused);
    EXPECT_FALSE(c.focused);

    EXPECT_TRUE(harbour::CycleTextInputFocus(fields, true));
    EXPECT_TRUE(a.focused);
    EXPECT_FALSE(b.focused);

    EXPECT_TRUE(harbour::CycleTextInputFocus(fields, true));
    EXPECT_TRUE(c.focused);
    EXPECT_FALSE(a.focused);
}

TEST(UiFileTreeTest, SingleFileTorrentStaysFlatWithoutFolderWrapper) {
    harbour::FileTreeModel tree;
    const std::array<harbour::FileTreeEntryInput, 1> files{{
        {"ubuntu-24.04.iso", 1024ULL, 512ULL, harbour::FilePriority::Normal},
    }};
    tree.Rebuild(files);
    const auto& rows = tree.VisibleRows();
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_FALSE(rows[0].is_folder);
    EXPECT_EQ(rows[0].depth, 0U);
    EXPECT_EQ(rows[0].name, "ubuntu-24.04.iso");
    EXPECT_EQ(rows[0].file_index, 0U);
    EXPECT_EQ(rows[0].check_state, harbour::TriState::Checked);
    EXPECT_EQ(rows[0].priority_summary, harbour::FolderPrioritySummary::Normal);
}

TEST(UiFileTreeTest, BuildsHierarchyAggregatesRollupsAndPreservesCollapse) {
    harbour::FileTreeModel tree;
    const std::array<harbour::FileTreeEntryInput, 4> files{{
        {"a/file1.bin", 100ULL, 50ULL, harbour::FilePriority::High},
        {"a\\sub\\file2.bin", 200ULL, 200ULL, harbour::FilePriority::Skip},
        {"ab/file3.bin", 400ULL, 100ULL, harbour::FilePriority::Normal},
        {"readme.txt", 50ULL, 50ULL, harbour::FilePriority::Normal},
    }};
    tree.Rebuild(files);
    const auto& rows = tree.VisibleRows();
    // Order: folder 'a' (depth 0), folder 'sub' (depth 1), file2 (depth 2), file1 (depth 1),
    // folder 'ab' (depth 0), file3 (depth 1), readme.txt (depth 0) -> 7 rows
    ASSERT_EQ(rows.size(), 7U);
    EXPECT_TRUE(rows[0].is_folder);
    EXPECT_EQ(rows[0].name, "a");
    EXPECT_EQ(rows[0].total_bytes, 300ULL);
    EXPECT_EQ(rows[0].completed_bytes, 250ULL);
    EXPECT_EQ(rows[0].check_state, harbour::TriState::Indeterminate);
    EXPECT_EQ(rows[0].priority_summary, harbour::FolderPrioritySummary::Mixed);
    EXPECT_FALSE(rows[0].is_last_sibling);
    EXPECT_TRUE(rows[6].is_last_sibling);
    EXPECT_EQ(rows[1].branch_mask, 1U); // 'a' has sibling folders/files below it
    EXPECT_EQ(rows[5].branch_mask, 1U); // 'ab' has 'readme.txt' below it

    // Sibling prefix 'ab' is separate from 'a'
    EXPECT_TRUE(rows[4].is_folder);
    EXPECT_EQ(rows[4].name, "ab");
    EXPECT_EQ(rows[4].total_bytes, 400ULL);

    const auto a_desc = tree.DescendantFileIndices(rows[0].node_id);
    ASSERT_EQ(a_desc.size(), 2U);

    // Collapse 'a' and verify rebuild preserves collapsed state
    tree.ToggleExpand(rows[0].node_id);
    EXPECT_EQ(tree.VisibleRows().size(), 4U);
    tree.Rebuild(files);
    ASSERT_EQ(tree.VisibleRows().size(), 4U);
    EXPECT_FALSE(tree.VisibleRows()[0].expanded);

    tree.ExpandAll();
    EXPECT_EQ(tree.VisibleRows().size(), 7U);
}

TEST(UiLayoutTest, FormatsDiskStatsAndSelectionSummaryAndBatchOptions) {
    EXPECT_TRUE(harbour::FormatSelectionSummary(0, 1024).empty());
    EXPECT_TRUE(harbour::FormatSelectionSummary(1, 1024).empty());
    EXPECT_EQ(harbour::FormatSelectionSummary(3, 3ULL * 1024ULL * 1024ULL),
              "3 selected (3.00 MiB)");

    const std::array<std::string_view, 3> links{
        {"magnet:?xt=urn:btih:111", "", "magnet:?xt=urn:btih:222"}};
    EXPECT_EQ(harbour::JoinSelectedStrings(links),
              "magnet:?xt=urn:btih:111\r\nmagnet:?xt=urn:btih:222");

    // Uniform values stay populated; mixed values become std::nullopt
    const std::array<harbour::BatchTorrentOptionValues, 2> mixed{{
        {512000ULL, 102400ULL, 2.0, -1},
        {512000ULL, 204800ULL, 1.5, -1},
    }};
    const auto batch = harbour::ComputeBatchTorrentOptionsInit(mixed);
    ASSERT_TRUE(batch.download_limit_bps.has_value());
    EXPECT_EQ(*batch.download_limit_bps, 512000ULL);
    EXPECT_FALSE(batch.upload_limit_bps.has_value());
    EXPECT_FALSE(batch.seed_ratio_override.has_value());
    ASSERT_TRUE(batch.seed_time_override_minutes.has_value());
    EXPECT_EQ(*batch.seed_time_override_minutes, -1);
}

TEST(UiLayoutTest, ComputesTaskbarProgressSummaryAcrossStates) {
    // Empty or all complete -> None
    EXPECT_EQ(harbour::ComputeTaskbarProgress({}).mode, harbour::TaskbarProgressMode::None);
    const std::array<harbour::TaskbarTorrentProgressInput, 1> seeding{{
        {false, false, false, true, 1000ULL, 1000ULL},
    }};
    EXPECT_EQ(harbour::ComputeTaskbarProgress(seeding).mode, harbour::TaskbarProgressMode::None);

    // Downloading + complete -> Normal over incomplete bytes
    const std::array<harbour::TaskbarTorrentProgressInput, 2> mixed_dl{{
        {false, false, false, true, 2000ULL, 2000ULL},
        {true, false, false, false, 250ULL, 1000ULL},
    }};
    const auto dl_sum = harbour::ComputeTaskbarProgress(mixed_dl);
    EXPECT_EQ(dl_sum.mode, harbour::TaskbarProgressMode::Normal);
    EXPECT_EQ(dl_sum.completed, 250ULL);
    EXPECT_EQ(dl_sum.total, 1000ULL);

    // Paused only -> Paused
    const std::array<harbour::TaskbarTorrentProgressInput, 1> paused{{
        {false, true, false, false, 400ULL, 1000ULL},
    }};
    EXPECT_EQ(harbour::ComputeTaskbarProgress(paused).mode, harbour::TaskbarProgressMode::Paused);

    // Error overrides Normal
    const std::array<harbour::TaskbarTorrentProgressInput, 2> err{{
        {true, false, false, false, 250ULL, 1000ULL},
        {false, false, true, false, 100ULL, 1000ULL},
    }};
    EXPECT_EQ(harbour::ComputeTaskbarProgress(err).mode, harbour::TaskbarProgressMode::Error);
}

TEST(UiLayoutTest, FormatsPeerFlagsTooltipAndShareRatio) {
    harbour::PeerFlagsInput idle{};
    EXPECT_EQ(harbour::FormatPeerFlags(idle), "-");
    EXPECT_EQ(harbour::DescribePeerFlags(idle), "Idle peer connection");

    harbour::PeerFlagsInput full{
        .am_interested = true,
        .choked_by_peer = false,
        .peer_interested = true,
        .choking_peer = true,
        .encrypted = true,
        .is_utp = true,
        .incoming = true,
        .snubbed = false,
        .supports_v2 = true,
        .supports_holepunch = true,
        .upload_only = true,
    };
    EXPECT_EQ(harbour::FormatPeerFlags(full), "DuEPI2HO");
    const std::string tip = harbour::DescribePeerFlags(full);
    EXPECT_NE(tip.find("D: Downloading"), std::string::npos);
    EXPECT_NE(tip.find("u: Peer interested (choked)"), std::string::npos);
    EXPECT_NE(tip.find("P: uTP"), std::string::npos);
    EXPECT_NE(tip.find("H: Holepunch"), std::string::npos);
    EXPECT_NE(tip.find("O: Upload only"), std::string::npos);

    EXPECT_EQ(harbour::FormatShareRatio(0ULL, 0ULL), "0.00");
    EXPECT_EQ(harbour::FormatShareRatio(1024ULL, 0ULL), "inf");
    EXPECT_EQ(harbour::FormatShareRatio(1500ULL, 1000ULL), "1.50");

    EXPECT_EQ(harbour::ExtractIpFromEndpointString("[2001:db8::1]:51413"), "2001:db8::1");
    EXPECT_EQ(harbour::ExtractIpFromEndpointString("[::1]:6881"), "::1");
    EXPECT_EQ(harbour::ExtractIpFromEndpointString("127.0.0.1:51413"), "127.0.0.1");
    EXPECT_EQ(harbour::ExtractIpFromEndpointString("2001:db8::2"), "2001:db8::2");
}

TEST(UiLayoutTest, MatchesTorrentSearchFilterAcrossAllModes) {
    const std::array<std::string, 2> tags{"linux", "iso"};
    const std::array<std::string, 1> trackers{"https://tracker.ubuntu.com/announce"};
    const harbour::TorrentSearchInput t{
        .name = "Ubuntu-24.04-Desktop-AMD64.iso",
        .category = "Distros",
        .tags = tags,
        .tracker_urls = trackers,
        .save_path = "D:/Downloads/Linux",
        .info_hash_hex = "deadbeef0123456789abcdef",
        .info_hash_v2_hex = "cafebabe99887766",
    };

    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "", harbour::SearchFilterBy::All));
    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "ubuntu", harbour::SearchFilterBy::All));
    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "CAFEBABE", harbour::SearchFilterBy::All));
    EXPECT_FALSE(harbour::MatchesTorrentSearchFilter(t, "fedora", harbour::SearchFilterBy::All));

    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "desktop", harbour::SearchFilterBy::Name));
    EXPECT_FALSE(harbour::MatchesTorrentSearchFilter(t, "distros", harbour::SearchFilterBy::Name));
    EXPECT_TRUE(
        harbour::MatchesTorrentSearchFilter(t, "distros", harbour::SearchFilterBy::Category));
    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "ISO", harbour::SearchFilterBy::Tag));
    EXPECT_TRUE(
        harbour::MatchesTorrentSearchFilter(t, "tracker.ubuntu", harbour::SearchFilterBy::Tracker));
    EXPECT_TRUE(
        harbour::MatchesTorrentSearchFilter(t, "D:/Downloads", harbour::SearchFilterBy::SavePath));
    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "deadbeef", harbour::SearchFilterBy::Hash));
    EXPECT_TRUE(harbour::MatchesTorrentSearchFilter(t, "cafebabe", harbour::SearchFilterBy::Hash));
    EXPECT_FALSE(harbour::MatchesTorrentSearchFilter(t, "ubuntu", harbour::SearchFilterBy::Hash));
}

TEST(UiLayoutTest, ComputesSearchClearRectInsideSearchBox) {
    const harbour::UiRect box{100.0F, 10.0F, 220.0F, 28.0F};
    const harbour::UiRect clr = harbour::ComputeSearchClearRect(box);
    EXPECT_GE(clr.x, box.x);
    EXPECT_LE(clr.x + clr.w, box.x + box.w);
    EXPECT_GE(clr.y, box.y);
    EXPECT_LE(clr.y + clr.h, box.y + box.h);
    EXPECT_FLOAT_EQ(clr.w, 18.0F);
    EXPECT_FLOAT_EQ(clr.h, 18.0F);
}

TEST(UiLayoutTest, PostDownloadStateMachineHandlesTransitionCancelAndExecute) {
    harbour::PostDownloadStateMachine sm;
    const auto t0 = std::chrono::steady_clock::now();

    // Selecting an action while idle does not start countdown until downloads are seen
    sm.SetAction(harbour::PostDownloadAction::Sleep);
    EXPECT_EQ(sm.OnTick(false, t0), harbour::PostDownloadAction::None);
    EXPECT_FALSE(sm.IsCountdownActive());

    // Active downloads seen, then all complete -> 30s countdown starts
    EXPECT_EQ(sm.OnTick(true, t0 + std::chrono::seconds(1)), harbour::PostDownloadAction::None);
    EXPECT_EQ(sm.OnTick(false, t0 + std::chrono::seconds(2)), harbour::PostDownloadAction::None);
    EXPECT_TRUE(sm.IsCountdownActive());
    EXPECT_EQ(sm.RemainingSeconds(t0 + std::chrono::seconds(2)), 30);
    EXPECT_EQ(sm.RemainingSeconds(t0 + std::chrono::seconds(12)), 20);

    // Starting a new download cancels countdown without clearing selected action
    EXPECT_EQ(sm.OnTick(true, t0 + std::chrono::seconds(15)), harbour::PostDownloadAction::None);
    EXPECT_FALSE(sm.IsCountdownActive());
    EXPECT_EQ(sm.Action(), harbour::PostDownloadAction::Sleep);

    // Transitioning back to idle starts fresh 30s countdown and fires on expiry
    EXPECT_EQ(sm.OnTick(false, t0 + std::chrono::seconds(20)), harbour::PostDownloadAction::None);
    EXPECT_TRUE(sm.IsCountdownActive());
    EXPECT_EQ(sm.OnTick(false, t0 + std::chrono::seconds(50)), harbour::PostDownloadAction::Sleep);
    EXPECT_FALSE(sm.IsCountdownActive());
    EXPECT_EQ(sm.Action(), harbour::PostDownloadAction::None);

    // Cancel() and ExecuteNow()
    sm.SetAction(harbour::PostDownloadAction::ExitHarbour);
    EXPECT_EQ(sm.OnTick(true, t0 + std::chrono::seconds(60)), harbour::PostDownloadAction::None);
    EXPECT_EQ(sm.OnTick(false, t0 + std::chrono::seconds(61)), harbour::PostDownloadAction::None);
    EXPECT_TRUE(sm.IsCountdownActive());
    sm.Cancel();
    EXPECT_FALSE(sm.IsCountdownActive());
    EXPECT_EQ(sm.Action(), harbour::PostDownloadAction::None);

    sm.SetAction(harbour::PostDownloadAction::Hibernate);
    EXPECT_EQ(sm.ExecuteNow(), harbour::PostDownloadAction::Hibernate);
    EXPECT_EQ(sm.Action(), harbour::PostDownloadAction::None);
}

TEST(UiLayoutTest, ScrollStateTrackDragInsetAndBounds) {
    harbour::ScrollState s;
    s.SetBounds(100.0F, 200.0F);
    EXPECT_FLOAT_EQ(s.MaxScroll(), 0.0F);
    EXPECT_FLOAT_EQ(s.ScrollbarInset(), 0.0F);

    s.SetBounds(500.0F, 100.0F);
    EXPECT_FLOAT_EQ(s.MaxScroll(), 400.0F);
    EXPECT_GT(s.ScrollbarInset(), 0.0F);

    const harbour::UiRect container{0.0F, 0.0F, 200.0F, 100.0F};
    const harbour::UiRect track = harbour::ScrollState::ScrollbarTrackRect(container);
    EXPECT_FLOAT_EQ(track.w, 10.0F);
    EXPECT_FLOAT_EQ(track.x, 188.0F);
    EXPECT_FLOAT_EQ(track.h, 96.0F);

    EXPECT_FALSE(s.BeginScrollbarDrag(track, 10.0F, 10.0F));
    EXPECT_FALSE(s.scrollbar_dragging);

    // Grab thumb near top and drag to bottom
    const harbour::UiRect thumb = s.ScrollbarThumbRect(track);
    EXPECT_TRUE(s.BeginScrollbarDrag(track, thumb.x + 2.0F, thumb.y + 4.0F));
    EXPECT_TRUE(s.scrollbar_dragging);
    EXPECT_TRUE(s.UpdateScrollbarDrag(track, track.y + track.h));
    EXPECT_FLOAT_EQ(s.offset_y, s.MaxScroll());
    EXPECT_FLOAT_EQ(s.target_offset_y, s.MaxScroll());

    s.EndScrollbarDrag();
    EXPECT_FALSE(s.scrollbar_dragging);

    // Track click outside thumb jumps toward clicked position
    EXPECT_TRUE(s.BeginScrollbarDrag(track, track.x + 2.0F, track.y + 4.0F));
    EXPECT_LT(s.offset_y, s.MaxScroll());
    s.EndScrollbarDrag();
}

TEST(UiTextInputTest, WordNavigationDeletionAndSelectWordAt) {
    harbour::TextInputState inp;
    inp.SetText("alpha beta_2 gamma");
    EXPECT_EQ(inp.cursor, 18U);

    inp.MoveWordLeft(false);
    EXPECT_EQ(inp.cursor, 13U);
    inp.MoveWordLeft(true);
    EXPECT_EQ(inp.cursor, 6U);
    EXPECT_EQ(inp.SelectedText(), "beta_2 ");

    inp.MoveWordRight(false);
    EXPECT_EQ(inp.cursor, 13U);
    inp.DeleteWordBackward();
    EXPECT_EQ(inp.text, "alpha gamma");

    inp.MoveHome(false);
    inp.DeleteWordForward();
    EXPECT_EQ(inp.text, "gamma");

    inp.SetText("one two_three four");
    inp.SelectWordAt(6U);
    EXPECT_EQ(inp.SelectedText(), "two_three");
}

TEST(UiTextInputTest, CoalescedUndoAndRedoHistory) {
    harbour::TextInputState inp;
    inp.Focus();
    for (char ch : std::string_view("hello")) {
        inp.InsertChar(static_cast<std::uint32_t>(ch));
    }
    inp.InsertChar(' ');
    for (char ch : std::string_view("world")) {
        inp.InsertChar(static_cast<std::uint32_t>(ch));
    }
    EXPECT_EQ(inp.text, "hello world");
    EXPECT_TRUE(inp.CanUndo());

    EXPECT_TRUE(inp.Undo());
    EXPECT_EQ(inp.text, "hello ");
    EXPECT_TRUE(inp.Undo());
    EXPECT_EQ(inp.text, "");
    EXPECT_FALSE(inp.Undo());

    EXPECT_TRUE(inp.Redo());
    EXPECT_EQ(inp.text, "hello ");
    EXPECT_TRUE(inp.Redo());
    EXPECT_EQ(inp.text, "hello world");
    EXPECT_FALSE(inp.Redo());
}

TEST(UiTextInputTest, HandleTextInputKeyClipboardAndStickyScroll) {
    harbour::TextInputState inp;
    inp.SetText("harbour client");
    std::string clip = "seed";
    const harbour::TextInputKeyCallbacks cb{
        [&]() { return clip; },
        [&](std::string_view s) { clip.assign(s); },
    };

    bool modified = false;
    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 'A', true, false, cb, &modified));
    EXPECT_FALSE(modified);
    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 'C', true, false, cb, &modified));
    EXPECT_EQ(clip, "harbour client");

    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 0x27U /*VK_RIGHT*/, false, false, cb, &modified));
    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 0x25U /*VK_LEFT*/, true, false, cb, &modified));
    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 0x08U /*VK_BACK*/, true, false, cb, &modified));
    EXPECT_TRUE(modified);
    EXPECT_EQ(inp.text, "client");

    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 'Z', true, false, cb, &modified));
    EXPECT_TRUE(modified);
    EXPECT_EQ(inp.text, "harbour client");

    EXPECT_TRUE(harbour::HandleTextInputKey(inp, 'Z', true, true, cb, &modified));
    EXPECT_TRUE(modified);
    EXPECT_EQ(inp.text, "client");

    inp.EnsureCursorVisible(220.0F, 100.0F, 6.0F);
    EXPECT_FLOAT_EQ(inp.scroll_x, 126.0F);
    inp.EnsureCursorVisible(150.0F, 100.0F, 6.0F);
    EXPECT_FLOAT_EQ(inp.scroll_x, 126.0F);
    inp.EnsureCursorVisible(10.0F, 100.0F, 6.0F);
    EXPECT_FLOAT_EQ(inp.scroll_x, 4.0F);

    EXPECT_EQ(inp.RegisterClick(10.0F, 10.0F), 1U);
    EXPECT_EQ(inp.RegisterClick(11.0F, 10.0F), 2U);
    EXPECT_EQ(inp.RegisterClick(11.0F, 10.0F), 3U);
    EXPECT_EQ(inp.RegisterClick(11.0F, 10.0F), 1U);
}

TEST(UiLayoutTest, ReordersAndPersistsColumnOrderWithNormalization) {
    const std::array<std::size_t, 5> partial{3U, 1U, 3U, 99U, 0U};
    const auto norm = harbour::NormalizeColumnOrder(partial);
    EXPECT_EQ(norm[0], 3U);
    EXPECT_EQ(norm[1], 1U);
    EXPECT_EQ(norm[2], 0U);
    EXPECT_EQ(norm[3], 2U);
    EXPECT_EQ(norm[16], 16U);

    auto order = harbour::kDefaultColumnOrder;
    std::array<float, harbour::kTableColumnCount> widths{};
    widths[0] = 40.0F;
    widths[1] = 200.0F;
    widths[2] = 80.0F;

    EXPECT_EQ(harbour::HitTestColumnHeaderOrdered(50.0F, widths, order), 1U);
    EXPECT_EQ(harbour::HitTestColumnDividerOrdered(40.0F, widths, order), 0U);

    const auto drop = harbour::ComputeColumnDropTarget(260.0F, widths, order);
    EXPECT_EQ(drop.visual_slot, 2U);
    harbour::ReorderColumn(order, 0U, 2U);
    EXPECT_EQ(order[0], 1U);
    EXPECT_EQ(order[1], 0U);
    EXPECT_EQ(order[2], 2U);
    EXPECT_EQ(harbour::HitTestColumnHeaderOrdered(10.0F, widths, order), 1U);
    EXPECT_EQ(harbour::HitTestColumnHeaderOrdered(210.0F, widths, order), 0U);

    harbour::UiState state;
    state.column_order = order;
    const auto decoded = harbour::DecodeUiState(harbour::EncodeUiState(state));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->column_order, order);

    constexpr std::string_view legacy = "d11:sort_columni2e14:sort_ascendingi0ee";
    const auto legacy_dec = harbour::DecodeUiState(std::as_bytes(std::span(legacy)));
    ASSERT_TRUE(legacy_dec.has_value());
    EXPECT_EQ(legacy_dec->column_order, harbour::kDefaultColumnOrder);
}

TEST(UiLayoutTest, FiltersFileTreeWhilePreservingIndicesAndCollapseState) {
    harbour::FileTreeModel tree;
    const std::array<harbour::FileTreeEntryInput, 3> files{{
        {"docs/readme.txt", 100U, 100U, harbour::FilePriority::Normal},
        {"src/main.cpp", 200U, 50U, harbour::FilePriority::High},
        {"src/util.hpp", 150U, 0U, harbour::FilePriority::Skip},
    }};
    tree.Rebuild(files);
    ASSERT_GE(tree.VisibleRows().size(), 2U);
    // Collapse "src"
    for (const auto& r : tree.VisibleRows()) {
        if (r.is_folder && r.name == "src") {
            tree.ToggleExpand(r.node_id);
            break;
        }
    }
    EXPECT_EQ(tree.VisibleRows().size(), 3U); // docs, readme.txt, src (collapsed)

    tree.Rebuild(files, "MAIN");
    EXPECT_EQ(tree.MatchedFileIndices(), std::vector<std::size_t>{1U});
    ASSERT_EQ(tree.VisibleRows().size(), 2U); // src (force-expanded), main.cpp
    EXPECT_EQ(tree.VisibleRows()[1].file_index, 1U);

    // Clearing filter restores collapsed state of "src"
    tree.Rebuild(files);
    EXPECT_EQ(tree.VisibleRows().size(), 3U);
}

TEST(UiLayoutTest, SortsPeerAndTrackerIndicesDeterministically) {
    const std::array<harbour::PeerSnapshot, 3> peers{{
        harbour::PeerSnapshot{
            .address = "10.0.0.2:51413", .client = {}, .download_bps = 100.0, .upload_bps = 50.0},
        harbour::PeerSnapshot{
            .address = "10.0.0.1:51413", .client = {}, .download_bps = 100.0, .upload_bps = 200.0},
        harbour::PeerSnapshot{
            .address = "10.0.0.3:51413", .client = {}, .download_bps = 500.0, .upload_bps = 10.0},
    }};
    const auto by_dl = harbour::SortPeerIndices(peers, harbour::PeerSortColumn::DownSpeed, false);
    EXPECT_EQ(by_dl, (std::vector<std::size_t>{2U, 1U, 0U}));
    const auto by_addr = harbour::SortPeerIndices(peers, harbour::PeerSortColumn::Address, true);
    EXPECT_EQ(by_addr, (std::vector<std::size_t>{1U, 0U, 2U}));

    const std::array<harbour::TrackerSnapshot, 3> trackers{{
        {.url = "udp://b.test:80", .status = "Working", .seeders = 5U, .completed = 10U},
        {.url = "udp://a.test:80", .status = "Error", .seeders = 20U, .completed = 2U},
        {.url = "udp://c.test:80",
         .status = "Working",
         .seeders = 5U,
         .leechers = 9U,
         .completed = 30U},
    }};
    EXPECT_EQ(harbour::SortTrackerIndices(trackers, std::nullopt, false),
              (std::vector<std::size_t>{0U, 1U, 2U}));
    EXPECT_EQ(harbour::SortTrackerIndices(trackers, harbour::TrackerSortColumn::Seeds, false),
              (std::vector<std::size_t>{1U, 2U, 0U}));
}

TEST(UiLayoutTest, BlurResetsScrollAndHelpersSortRatioAndMatchTorrentExtension) {
    harbour::TextInputState input;
    input.SetText("C:/very/long/path/that/scrolled");
    input.Focus();
    input.scroll_x = 120.0F;
    input.Blur();
    EXPECT_FLOAT_EQ(input.scroll_x, 0.0F);

    EXPECT_LT(harbour::ShareRatioSortValue(100ULL, 200ULL),
              harbour::ShareRatioSortValue(200ULL, 200ULL));
    EXPECT_LT(harbour::ShareRatioSortValue(500ULL, 1000ULL),
              harbour::ShareRatioSortValue(300ULL, 300ULL));
    EXPECT_DOUBLE_EQ(harbour::ShareRatioSortValue(0ULL, 0ULL), 0.0);
    EXPECT_GT(harbour::ShareRatioSortValue(500ULL, 0ULL),
              harbour::ShareRatioSortValue(100ULL, 0ULL));

    const std::array<std::filesystem::path, 3> mixed_drop{"C:/tmp/a.torrent", "C:/tmp/folder",
                                                          "C:/tmp/b.TORRENT"};
    const auto mixed = harbour::ClassifyDroppedPaths(mixed_drop);
    EXPECT_EQ(mixed.torrent_files.size(), 2U);
    EXPECT_FALSE(mixed.create_source.has_value());

    const std::array<std::filesystem::path, 2> folder_drop{"C:/tmp/my_release", "C:/tmp/extra.bin"};
    const auto folder = harbour::ClassifyDroppedPaths(folder_drop);
    EXPECT_TRUE(folder.torrent_files.empty());
    ASSERT_TRUE(folder.create_source.has_value());
    EXPECT_EQ(*folder.create_source, std::filesystem::path("C:/tmp/my_release"));

    const auto empty_drop = harbour::ClassifyDroppedPaths({});
    EXPECT_TRUE(empty_drop.torrent_files.empty());
    EXPECT_FALSE(empty_drop.create_source.has_value());

    EXPECT_TRUE(harbour::HasTorrentExtension(std::filesystem::path("movie.torrent")));
    EXPECT_TRUE(harbour::HasTorrentExtension(std::filesystem::path("movie.TORRENT")));
    EXPECT_TRUE(harbour::HasTorrentExtension(std::filesystem::path("movie.Torrent")));
    EXPECT_FALSE(harbour::HasTorrentExtension(std::filesystem::path("movie.txt")));
}

TEST(UiLayoutTest, ResponsiveLayoutHelpersPreventOverflowAndClipping) {
    // 1. Status bar visibility progressively hides secondary metrics (end of span)
    const std::array<float, 7> metric_widths{110.0F, 110.0F, 34.0F, 80.0F, 95.0F, 90.0F, 100.0F};
    const auto all_fit = harbour::ComputeStatusBarVisibility(800.0F, 120.0F, metric_widths, 3U);
    ASSERT_EQ(all_fit.size(), 7U);
    for (bool v : all_fit) {
        EXPECT_TRUE(v);
    }
    const auto tight = harbour::ComputeStatusBarVisibility(500.0F, 120.0F, metric_widths, 3U);
    ASSERT_EQ(tight.size(), 7U);
    EXPECT_TRUE(tight[0]);
    EXPECT_TRUE(tight[1]);
    EXPECT_TRUE(tight[2]);
    EXPECT_FALSE(tight[5]);
    EXPECT_FALSE(tight[6]);

    // 2. Toolbar search shrinks smoothly before disappearing
    const auto full_tb = harbour::ComputeToolbarSearchLayout(240.0F, 1000.0F, 8.0F, 28.0F);
    EXPECT_FLOAT_EQ(full_tb.search.w, 240.0F);

    const auto mid_tb = harbour::ComputeToolbarSearchLayout(240.0F, 430.0F, 8.0F, 28.0F);
    EXPECT_GE(mid_tb.search.w, 120.0F);
    EXPECT_LT(mid_tb.search.w, 240.0F);

    const auto cramped_tb = harbour::ComputeToolbarSearchLayout(240.0F, 350.0F, 8.0F, 28.0F);
    EXPECT_FLOAT_EQ(cramped_tb.search.w, 0.0F);

    // 3. Inspector tab widths compress cleanly inside narrow viewports
    const std::array<float, 5> ideal_tabs{86.0F, 90.0F, 76.0F, 88.0F, 66.0F};
    const auto compressed = harbour::ComputeInspectorTabWidths(340.0F, ideal_tabs);
    ASSERT_EQ(compressed.size(), 5U);
    float sum_w = 0.0F;
    for (float w : compressed) {
        sum_w += w;
    }
    EXPECT_LE(sum_w, 340.5F);

    // 4. Split height clamping keeps table visible
    EXPECT_LE(harbour::ClampSplitBottomHeight(300.0F, 320.0F, 120.0F, 110.0F), 200.0F);

    // 5. Short-track scrollbar thumb never exceeds track height
    harbour::ScrollState short_scroll;
    short_scroll.SetBounds(200.0F, 16.0F);
    const auto thumb = short_scroll.ScrollbarThumbRect(harbour::UiRect{0.0F, 0.0F, 10.0F, 16.0F});
    EXPECT_LE(thumb.h, 16.0F);

    // 6. Tall dropdown popup clamps within viewport
    harbour::DropdownState tall_dd;
    for (int i = 0; i < 30; ++i) {
        tall_dd.options.push_back("Interface " + std::to_string(i));
    }
    harbour::LayoutDropdownPopup(tall_dd, harbour::UiRect{100.0F, 120.0F, 200.0F, 26.0F}, 600.0F,
                                 400.0F, 24.0F, 200.0F);
    EXPECT_GE(tall_dd.popup_rect.y, 4.0F);
    EXPECT_LE(tall_dd.popup_rect.y + tall_dd.popup_rect.h, 396.0F);
}

TEST(UiLayoutTest, KeyboardSelectionRangeMenuSteppingAndTrackerErrorHelpers) {
    const auto r1 = harbour::ComputeAnchorSelectionRange(2U, 5U);
    EXPECT_EQ(r1.first, 2U);
    EXPECT_EQ(r1.second, 5U);
    const auto r2 = harbour::ComputeAnchorSelectionRange(5U, 3U);
    EXPECT_EQ(r2.first, 3U);
    EXPECT_EQ(r2.second, 5U);

    // Selectable: [true, false (sep), false (disabled), true, true]
    const std::array<bool, 5> selectable{true, false, false, true, true};
    EXPECT_EQ(harbour::StepSelectableIndex(selectable, std::nullopt, 1), 0U);
    EXPECT_EQ(harbour::StepSelectableIndex(selectable, 0U, 1), 3U);
    EXPECT_EQ(harbour::StepSelectableIndex(selectable, 4U, 1), 0U);
    EXPECT_EQ(harbour::StepSelectableIndex(selectable, 0U, -1), 4U);

    EXPECT_TRUE(harbour::IsTrackerErrorStatus("Error: timeout"));
    EXPECT_TRUE(harbour::IsTrackerErrorStatus("Announce FAILED"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Working"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Scraped"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Pending"));
}

TEST(UpdateCheckerTest, ParsesSemVerComparesAndParsesGitHubReleaseJson) {
    const auto v1 = harbour::ParseSemVer("0.0.1");
    const auto v2 = harbour::ParseSemVer("v0.0.2");
    const auto v2_rc = harbour::ParseSemVer("v0.0.2-rc1");
    ASSERT_TRUE(v1.has_value());
    ASSERT_TRUE(v2.has_value());
    ASSERT_TRUE(v2_rc.has_value());
    EXPECT_LT(harbour::CompareSemVer(*v1, *v2), 0);
    EXPECT_LT(harbour::CompareSemVer(*v2_rc, *v2), 0);
    EXPECT_TRUE(harbour::IsUpdateAvailable("0.0.1", "v0.0.2"));
    EXPECT_FALSE(harbour::IsUpdateAvailable("0.0.1", "v0.0.1"));
    EXPECT_FALSE(harbour::IsUpdateAvailable("0.0.2", "v0.0.1"));
    EXPECT_FALSE(harbour::ParseSemVer("invalid").has_value());

    constexpr std::string_view kJson = R"json({
        "tag_name": "v0.0.2",
        "name": "Harbour v0.0.2",
        "html_url": "https://github.com/islahulkafa/harbour/releases/tag/v0.0.2",
        "draft": false,
        "prerelease": false,
        "body": "## [0.0.2]\r\n- Added \"quoted\" feature\n- Fixed \\path",
        "assets": [
            {"name": "harbour-0.0.2-win64-portable.zip", "browser_download_url": "https://example.test/portable.zip"},
            {"name": "harbour-0.0.2-win64-setup.exe", "browser_download_url": "https://example.test/setup.exe"}
        ]
    })json";
    const auto parsed = harbour::ParseGitHubReleaseJson(kJson);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->tag_name, "v0.0.2");
    EXPECT_EQ(parsed->version, "0.0.2");
    EXPECT_FALSE(parsed->draft);
    EXPECT_FALSE(parsed->prerelease);
    EXPECT_EQ(parsed->installer_url, "https://example.test/setup.exe");
    EXPECT_EQ(parsed->portable_url, "https://example.test/portable.zip");
    EXPECT_NE(parsed->body.find("Added \"quoted\" feature"), std::string::npos);
    EXPECT_NE(parsed->body.find("Fixed \\path"), std::string::npos);

    EXPECT_FALSE(harbour::ParseGitHubReleaseJson("{}").has_value());
    EXPECT_FALSE(harbour::ParseGitHubReleaseJson("not json").has_value());

    harbour::UiState ui_st;
    ui_st.last_save_dir = "D:/Downloads";
    ui_st.search_history = {"linux iso", "ubuntu 24.04"};
    const auto ui_dec = harbour::DecodeUiState(harbour::EncodeUiState(ui_st));
    ASSERT_TRUE(ui_dec.has_value());
    EXPECT_EQ(ui_dec->search_history, ui_st.search_history);
    EXPECT_EQ(ui_dec->last_save_dir, "D:/Downloads");

    constexpr std::string_view kMd =
        "## [0.0.1] - 2026-12-16\n\n"
        "### Added\n"
        "- **Engine**: Supports `BEP 52` and [Docs](https://example.test).\n";
    const auto md = harbour::ParseReleaseNotesMarkdown(kMd);
    ASSERT_EQ(md.size(), 4U);
    EXPECT_EQ(md[0].kind, harbour::MarkdownBlockKind::Heading2);
    EXPECT_EQ(md[1].kind, harbour::MarkdownBlockKind::Blank);
    EXPECT_EQ(md[2].kind, harbour::MarkdownBlockKind::Heading3);
    EXPECT_EQ(md[3].kind, harbour::MarkdownBlockKind::Bullet);
    ASSERT_EQ(md[3].spans.size(), 4U);
    EXPECT_EQ(md[3].spans[0], (harbour::MarkdownSpan{"Engine", harbour::MarkdownSpanStyle::Bold}));
    EXPECT_EQ(md[3].spans[1],
              (harbour::MarkdownSpan{": Supports ", harbour::MarkdownSpanStyle::Normal}));
    EXPECT_EQ(md[3].spans[2], (harbour::MarkdownSpan{"BEP 52", harbour::MarkdownSpanStyle::Code}));
    EXPECT_EQ(md[3].spans[3],
              (harbour::MarkdownSpan{" and Docs.", harbour::MarkdownSpanStyle::Normal}));
}

TEST(UpdateCheckerTest, DecodesSurrogatePairsAndRejectsMalformedReleaseDocuments) {
    const auto release = harbour::ParseGitHubReleaseJson(
        R"({"tag_name":"v1.2.3","body":"\ud83d\ude80"})");
    ASSERT_TRUE(release.has_value());
    EXPECT_EQ(release->body, "\xF0\x9F\x9A\x80");
    EXPECT_FALSE(harbour::ParseGitHubReleaseJson(R"({"tag_name":"v1.2.3"} extra)"));
    EXPECT_FALSE(harbour::ParseGitHubReleaseJson(R"({"tag_name":"v1.2.3","assets":[null]})"));
}

TEST(UiLayoutTest, IsTrackerErrorStatusTreatsSkippedAsNeutral) {
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Skipped: UDP unavailable via HTTP proxy"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Skipped: error-like text ignored"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Working"));
    EXPECT_FALSE(harbour::IsTrackerErrorStatus("Pending"));
    EXPECT_TRUE(harbour::IsTrackerErrorStatus("Connection error"));
    EXPECT_TRUE(harbour::IsTrackerErrorStatus("Announce failed"));
}
