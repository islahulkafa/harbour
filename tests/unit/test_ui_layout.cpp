#include <gtest/gtest.h>

#include <array>
#include <cstddef>

#include "bencode/bencode.hpp"
#include "session/settings.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/ipc_codec.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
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
    std::array<float, 12> custom{};
    std::array<bool, 12> visible{false, false, true,  true,  true,  true,
                                 true,  false, false, false, false, false};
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
