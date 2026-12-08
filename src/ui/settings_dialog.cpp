#include "ui/settings_dialog.hpp"

#include "include/core/SkRRect.h"
#include "ui/widgets.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

constexpr std::array<std::string_view, 6> kSettingsTabs{
    "General", "Connection", "Speed", "Automation", "Queue", "Privacy"
};
constexpr float kRailW = 76.0F;
constexpr float kRailRowH = 76.0F;
constexpr float kRailPadTop = 0.0F;

[[nodiscard]] std::optional<std::size_t> HitTestSettingsRail(
    SkRect rail,
    float x,
    float y
) noexcept {
    if (!rail.contains(x, y)) {
        return std::nullopt;
    }
    const float rel_y = y - (rail.top() + kRailPadTop);
    if (rel_y < 0.0F) {
        return std::nullopt;
    }
    const auto idx = static_cast<std::size_t>(rel_y / kRailRowH);
    if (idx >= kSettingsTabs.size()) {
        return std::nullopt;
    }
    return idx;
}

[[nodiscard]] std::string FormatMinuteHhMm(std::uint16_t min_of_day) {
    const std::uint16_t clamped = std::min<std::uint16_t>(min_of_day, 1439U);
    return std::format("{:02d}:{:02d}", clamped / 60U, clamped % 60U);
}

[[nodiscard]] std::uint16_t ParseHhMmOr(std::string_view text, std::uint16_t fallback) noexcept {
    const std::size_t colon = text.find(':');
    if (colon == std::string_view::npos) {
        return fallback;
    }
    int hh = 0;
    int mm = 0;
    const auto [p1, e1] = std::from_chars(text.data(), text.data() + colon, hh);
    const auto [p2, e2] = std::from_chars(text.data() + colon + 1U, text.data() + text.size(), mm);
    if (e1 != std::errc{} || p1 != text.data() + colon ||
        e2 != std::errc{} || p2 != text.data() + text.size() ||
        hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        return fallback;
    }
    return static_cast<std::uint16_t>(hh * 60 + mm);
}

[[nodiscard]] std::string_view ScheduleDaysLabel(ScheduleDays d) noexcept {
    switch (d) {
    case ScheduleDays::EveryDay:
        return "Every day";
    case ScheduleDays::Weekdays:
        return "Weekdays";
    case ScheduleDays::Weekends:
        return "Weekends";
    }
    return "Every day";
}

[[nodiscard]] std::uint64_t ParseUintOr(std::string_view text, std::uint64_t fallback) noexcept {
    if (text.empty()) {
        return fallback;
    }
    std::uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    return (ec == std::errc() && ptr == text.data() + text.size()) ? val : fallback;
}

[[nodiscard]] std::string_view EncryptionLabel(EncryptionPolicy policy) noexcept {
    switch (policy) {
    case EncryptionPolicy::Disable:
        return "Disabled";
    case EncryptionPolicy::Prefer:
        return "Prefer";
    case EncryptionPolicy::Require:
        return "Require";
    }
    return "Prefer";
}

[[nodiscard]] std::string_view TransportModeLabel(TransportMode mode) noexcept {
    switch (mode) {
    case TransportMode::PreferUtp:
        return "Prefer uTP";
    case TransportMode::TcpOnly:
        return "TCP only";
    case TransportMode::UtpOnly:
        return "uTP only";
    }
    return "Prefer uTP";
}

[[nodiscard]] std::string_view ThemeModeLabel(ThemeMode mode) noexcept {
    switch (mode) {
    case ThemeMode::System:
        return "System";
    case ThemeMode::Dark:
        return "Dark";
    case ThemeMode::Light:
        return "Light";
    }
    return "System";
}

void DrawMaskedInput(
    SkCanvas* canvas,
    SkRect rect,
    const TextInputState& state,
    const SkFont& font,
    const ThemePalette& palette,
    bool cursor_visible,
    bool enabled = true
) {
    TextInputState masked = state;
    masked.text.assign(state.text.size(), '*');
    DrawSearchInput(canvas, rect, masked, font, palette, cursor_visible, false, enabled);
}

} // namespace

void SettingsDialog::Open(
    const SessionSettings& current,
    bool associations_registered,
    std::size_t ip_filter_rules
) {
    associations_registered_ = associations_registered;
    ip_filter_rules_ = ip_filter_rules;
    active_tab_ = Tab::General;
    draft_ = current;

    save_dir_input_.SetText(current.download_dir.string());
    save_dir_input_.placeholder = "Default save folder";
    inc_dir_input_.SetText(current.storage_staging.incomplete_dir.string());
    inc_dir_input_.placeholder = "Incomplete downloads folder";
    port_input_.SetText(std::to_string(current.listen_port));
    port_input_.placeholder = "51413";
    dl_limit_input_.SetText(std::to_string(current.download_limit_bps / 1024ULL));
    dl_limit_input_.placeholder = "0";
    ul_limit_input_.SetText(std::to_string(current.upload_limit_bps / 1024ULL));
    ul_limit_input_.placeholder = "0";
    alt_dl_input_.SetText(std::to_string(current.alt_speed.download_limit_bps / 1024ULL));
    alt_dl_input_.placeholder = "256";
    alt_ul_input_.SetText(std::to_string(current.alt_speed.upload_limit_bps / 1024ULL));
    alt_ul_input_.placeholder = "64";
    sched_start_input_.SetText(FormatMinuteHhMm(current.alt_speed.start_minute));
    sched_start_input_.placeholder = "08:00";
    sched_end_input_.SetText(FormatMinuteHhMm(current.alt_speed.end_minute));
    sched_end_input_.placeholder = "23:00";
    watch_dir_input_.SetText({});
    watch_dir_input_.placeholder = "Watch folder path";
    watch_cat_input_.SetText({});
    watch_cat_input_.placeholder = "Optional category";
    ext_cmd_input_.SetText(current.completion.command_template);
    ext_cmd_input_.placeholder = "e.g. cmd.exe /c echo %N %F";
    selected_watch_.reset();

    proxy_host_input_.SetText(current.proxy.host);
    proxy_host_input_.placeholder = "127.0.0.1";
    proxy_port_input_.SetText(std::to_string(current.proxy.port));
    proxy_port_input_.placeholder = "1080";
    proxy_user_input_.SetText(current.proxy.username);
    proxy_user_input_.placeholder = "Optional";
    proxy_pass_input_.SetText(current.proxy.password);
    proxy_pass_input_.placeholder = "Optional";
    ip_filter_path_input_.SetText(current.ip_filter.file_path.string());
    ip_filter_path_input_.placeholder = "Blocklist file (.p2p, .dat, CIDR)";
    queue_dl_input_.SetText(std::to_string(current.queue.max_active_downloads));
    queue_dl_input_.placeholder = "3";
    queue_ul_input_.SetText(std::to_string(current.queue.max_active_seeds));
    queue_ul_input_.placeholder = "3";
    queue_total_input_.SetText(std::to_string(current.queue.max_active_total));
    queue_total_input_.placeholder = "5";
    seed_ratio_input_.SetText(std::format("{:.2f}", current.seed_ratio_limit));
    seed_ratio_input_.placeholder = "0.00";
    seed_time_input_.SetText(std::to_string(current.seed_time_limit_minutes));
    seed_time_input_.placeholder = "0";
    BlurAllInputs();

    result_.reset();
    tray_anim_.Snap(draft_.close_to_tray ? 1.0F : 0.0F);
    dht_anim_.Snap(draft_.enable_dht ? 1.0F : 0.0F);
    pex_anim_.Snap(draft_.enable_pex ? 1.0F : 0.0F);
    lsd_anim_.Snap(draft_.enable_lsd ? 1.0F : 0.0F);
    upnp_anim_.Snap(draft_.enable_port_mapping ? 1.0F : 0.0F);
    proxy_enabled_anim_.Snap(draft_.proxy.enabled ? 1.0F : 0.0F);
    proxy_leak_anim_.Snap(draft_.proxy.strict_leak_guard ? 1.0F : 0.0F);
    ip_filter_enabled_anim_.Snap(draft_.ip_filter.enabled ? 1.0F : 0.0F);
    ip_filter_trackers_anim_.Snap(draft_.ip_filter.filter_trackers ? 1.0F : 0.0F);
    queue_enabled_anim_.Snap(draft_.queue.enabled ? 1.0F : 0.0F);
    use_inc_dir_anim_.Snap(draft_.storage_staging.use_incomplete_dir ? 1.0F : 0.0F);
    append_hb_anim_.Snap(draft_.storage_staging.append_incomplete_ext ? 1.0F : 0.0F);
    notify_complete_anim_.Snap(draft_.completion.notify_on_complete ? 1.0F : 0.0F);
    sched_enabled_anim_.Snap(draft_.alt_speed.schedule_enabled ? 1.0F : 0.0F);
    run_ext_cmd_anim_.Snap(draft_.completion.run_external_command ? 1.0F : 0.0F);
    hovered_tab_.reset();
    for (auto& a : tab_hover_anims_) {
        a.Snap(0.0F);
    }
    tab_indicator_anim_.Snap(0.0F);
    open_ = true;
}

void SettingsDialog::BlurAllInputs() noexcept {
    save_dir_input_.Blur();
    inc_dir_input_.Blur();
    port_input_.Blur();
    dl_limit_input_.Blur();
    ul_limit_input_.Blur();
    alt_dl_input_.Blur();
    alt_ul_input_.Blur();
    sched_start_input_.Blur();
    sched_end_input_.Blur();
    watch_dir_input_.Blur();
    watch_cat_input_.Blur();
    ext_cmd_input_.Blur();
    proxy_host_input_.Blur();
    proxy_port_input_.Blur();
    proxy_user_input_.Blur();
    proxy_pass_input_.Blur();
    ip_filter_path_input_.Blur();
    queue_dl_input_.Blur();
    queue_ul_input_.Blur();
    queue_total_input_.Blur();
    seed_ratio_input_.Blur();
    seed_time_input_.Blur();
}

void SettingsDialog::Draw(
    SkCanvas* canvas,
    float win_w,
    float win_h,
    const SkFont& body_font,
    const ThemePalette& palette,
    bool cursor_visible
) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;
    tooltip_zones_.clear();

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect full =
        SkRect::MakeLTRB(12.0F, 12.0F, std::max(240.0F, win_w - 12.0F), std::max(120.0F, win_h - 12.0F));
    const float footer_top = full.bottom() - 40.0F;

    tab_bar_rect_ = SkRect::MakeLTRB(full.left(), full.top(), full.left() + kRailW, footer_top);
    SkPaint rail_bg;
    rail_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(tab_bar_rect_, rail_bg);

    static constexpr std::array<IconId, 6> kRailIcons{
        IconId::Settings,
        IconId::Globe,
        IconId::SpeedLimit,
        IconId::Folder,
        IconId::ArrowUpDown,
        IconId::Shield
    };
    const std::array<ColorRgba, 6> kRailColors{
        palette.icon_blue,
        palette.icon_teal,
        palette.icon_green,
        palette.icon_orange,
        palette.icon_purple,
        palette.icon_red
    };

    SkFont rail_font = body_font;
    rail_font.setSize(11.5F);

    const std::size_t tab_idx = static_cast<std::size_t>(active_tab_);
    for (std::size_t i = 0; i < kSettingsTabs.size(); ++i) {
        const SkRect row = SkRect::MakeXYWH(
            tab_bar_rect_.left(),
            tab_bar_rect_.top() + static_cast<float>(i) * kRailRowH,
            tab_bar_rect_.width(),
            kRailRowH
        );
        const bool active = (i == tab_idx);
        const bool hov = (hovered_tab_.has_value() && *hovered_tab_ == i);
        if (active || hov) {
            SkPaint rbg;
            rbg.setColor(ToSkColor(active ? palette.bg_selected : palette.bg_elevated));
            canvas->drawRect(row, rbg);
        }
        const SkRect ico = SkRect::MakeXYWH(row.centerX() - 12.0F, row.top() + 12.0F, 24.0F, 24.0F);
        DrawIcon(canvas, kRailIcons[i], ico, active ? palette.text_on_accent : kRailColors[i], 1.8F);
        DrawTextBox(
            canvas,
            kSettingsTabs[i],
            rail_font,
            active ? palette.text_on_accent : palette.text_primary,
            SkRect::MakeXYWH(row.left() + 2.0F, ico.bottom() + 6.0F, row.width() - 4.0F, 18.0F),
            TextAlign::Center,
            true
        );
        static constexpr std::array<std::string_view, 6> kRailTips{
            "General — Download folders, theme, and tray",
            "Connection — Port, speed limits, transport, and discovery",
            "Speed — Alternative speed limits and schedule",
            "Automation — Watch folders and completion hook",
            "Queue — Active download/seed limits and ratio",
            "Privacy — Encryption, SOCKS5 proxy, and IP blocklist"
        };
        tooltip_zones_.push_back(TooltipZone{
            UiRect{row.left(), row.top(), row.width(), row.height()},
            std::string(kRailTips[i])
        });
    }

    SkPaint rail_border;
    rail_border.setStyle(SkPaint::kStroke_Style);
    rail_border.setStrokeWidth(1.0F);
    rail_border.setColor(ToSkColor(palette.border_strong));
    canvas->drawRect(tab_bar_rect_.makeInset(0.5F, 0.5F), rail_border);

    const SkRect panel_box =
        SkRect::MakeLTRB(tab_bar_rect_.right() + 10.0F, full.top(), full.right(), footer_top);
    const SkRect content = SkRect::MakeLTRB(
        panel_box.left() + 12.0F, panel_box.top() + 24.0F, panel_box.right() - 12.0F, panel_box.bottom() - 8.0F
    );

    auto draw_split_sections = [&](std::string_view top_title, float top_h, std::string_view bot_title) {
        const SkRect top_box = SkRect::MakeXYWH(panel_box.left(), panel_box.top(), panel_box.width(), top_h);
        const SkRect bot_box = SkRect::MakeLTRB(panel_box.left(), top_box.bottom() + 10.0F, panel_box.right(), panel_box.bottom());
        DrawGroupBox(canvas, top_box, top_title, body_font, palette);
        DrawGroupBox(canvas, bot_box, bot_title, body_font, palette);
        return bot_box.top() + 24.0F;
    };

    save_rect_ = SkRect::MakeEmpty();
    browse_btn_ = SkRect::MakeEmpty();
    use_inc_dir_box_ = SkRect::MakeEmpty();
    inc_dir_rect_ = SkRect::MakeEmpty();
    inc_browse_btn_ = SkRect::MakeEmpty();
    append_hb_box_ = SkRect::MakeEmpty();
    notify_complete_box_ = SkRect::MakeEmpty();
    port_rect_ = SkRect::MakeEmpty();
    dl_rect_ = SkRect::MakeEmpty();
    ul_rect_ = SkRect::MakeEmpty();
    transport_btn_ = SkRect::MakeEmpty();
    enc_btn_ = SkRect::MakeEmpty();
    theme_btn_ = SkRect::MakeEmpty();
    dht_box_ = SkRect::MakeEmpty();
    pex_box_ = SkRect::MakeEmpty();
    lsd_box_ = SkRect::MakeEmpty();
    upnp_box_ = SkRect::MakeEmpty();
    tray_box_ = SkRect::MakeEmpty();
    assoc_btn_ = SkRect::MakeEmpty();
    proxy_enabled_box_ = SkRect::MakeEmpty();
    proxy_leak_box_ = SkRect::MakeEmpty();
    proxy_host_rect_ = SkRect::MakeEmpty();
    proxy_port_rect_ = SkRect::MakeEmpty();
    proxy_user_rect_ = SkRect::MakeEmpty();
    proxy_pass_rect_ = SkRect::MakeEmpty();
    ip_filter_enabled_box_ = SkRect::MakeEmpty();
    ip_filter_trackers_box_ = SkRect::MakeEmpty();
    ip_filter_path_rect_ = SkRect::MakeEmpty();
    ip_filter_browse_btn_ = SkRect::MakeEmpty();
    clear_banned_btn_ = SkRect::MakeEmpty();
    queue_enabled_box_ = SkRect::MakeEmpty();
    queue_dl_rect_ = SkRect::MakeEmpty();
    queue_ul_rect_ = SkRect::MakeEmpty();
    queue_total_rect_ = SkRect::MakeEmpty();
    seed_ratio_rect_ = SkRect::MakeEmpty();
    seed_time_rect_ = SkRect::MakeEmpty();
    alt_dl_rect_ = SkRect::MakeEmpty();
    alt_ul_rect_ = SkRect::MakeEmpty();
    sched_enabled_box_ = SkRect::MakeEmpty();
    sched_start_rect_ = SkRect::MakeEmpty();
    sched_end_rect_ = SkRect::MakeEmpty();
    sched_days_btn_ = SkRect::MakeEmpty();
    watch_dir_rect_ = SkRect::MakeEmpty();
    watch_browse_btn_ = SkRect::MakeEmpty();
    watch_cat_rect_ = SkRect::MakeEmpty();
    watch_add_btn_ = SkRect::MakeEmpty();
    watch_remove_btn_ = SkRect::MakeEmpty();
    watch_list_rect_ = SkRect::MakeEmpty();
    run_ext_cmd_box_ = SkRect::MakeEmpty();
    ext_cmd_rect_ = SkRect::MakeEmpty();

    float y = content.top();
    const float half_w = content.width() * 0.5F - 8.0F;

    if (active_tab_ == Tab::General) {
        const float sec2_y = draw_split_sections("Saving Management", 190.0F, "Interface & Integration");
        DrawTextBox(
            canvas,
            "Download folder",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F)
        );
        y += 20.0F;
        save_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, save_rect_, save_dir_input_, body_font, palette, cursor_visible);
        DrawToolbarButton(
            canvas,
            browse_btn_,
            "Browse",
            body_font,
            palette,
            browse_btn_.contains(mouse_x_, mouse_y_),
            false,
            true
        );
        y += 40.0F;

        use_inc_dir_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 26.0F);
        use_inc_dir_anim_.SetTarget(draft_.storage_staging.use_incomplete_dir ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, use_inc_dir_box_, draft_.storage_staging.use_incomplete_dir,
            "Use incomplete folder", body_font, palette, use_inc_dir_anim_.current
        );
        append_hb_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 26.0F);
        append_hb_anim_.SetTarget(draft_.storage_staging.append_incomplete_ext ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, append_hb_box_, draft_.storage_staging.append_incomplete_ext,
            "Append .!hb extension", body_font, palette, append_hb_anim_.current
        );
        y += 32.0F;

        inc_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        inc_browse_btn_ = SkRect::MakeXYWH(inc_dir_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        const bool inc_enabled = draft_.storage_staging.use_incomplete_dir;
        DrawSearchInput(
            canvas, inc_dir_rect_, inc_dir_input_, body_font, palette, cursor_visible, false, inc_enabled
        );
        DrawToolbarButton(
            canvas, inc_browse_btn_, "Browse", body_font, palette,
            inc_enabled && inc_browse_btn_.contains(mouse_x_, mouse_y_), false, inc_enabled
        );

        y = sec2_y;
        DrawTextBox(
            canvas, "Theme", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
            TextAlign::Left, false
        );
        theme_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(
            canvas,
            theme_btn_,
            ThemeModeLabel(draft_.theme_mode),
            body_font,
            palette,
            theme_btn_.contains(mouse_x_, mouse_y_),
            dropdown_.open && dropdown_.id == 1,
            true
        );
        tooltip_zones_.push_back(TooltipZone{
            UiRect{theme_btn_.left(), theme_btn_.top(), theme_btn_.width(), theme_btn_.height()},
            "Choose application color theme"
        });
        y += 42.0F;
        notify_complete_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        notify_complete_anim_.SetTarget(draft_.completion.notify_on_complete ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, notify_complete_box_, draft_.completion.notify_on_complete,
            "Notify on completion", body_font, palette, notify_complete_anim_.current
        );
        tray_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        tray_anim_.SetTarget(draft_.close_to_tray ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, tray_box_, draft_.close_to_tray, "Close to system tray", body_font, palette, tray_anim_.current
        );
        y += 40.0F;

        assoc_btn_ = SkRect::MakeXYWH(content.left(), y, 250.0F, 32.0F);
        DrawToolbarButton(
            canvas,
            assoc_btn_,
            associations_registered_ ? "Unregister .torrent & magnet links"
                                     : "Register .torrent & magnet links",
            body_font,
            palette,
            assoc_btn_.contains(mouse_x_, mouse_y_),
            false,
            true
        );
        DrawTextBox(
            canvas,
            associations_registered_ ? "Registered (user)" : "Not registered",
            body_font,
            associations_registered_ ? palette.status_seeding : palette.text_secondary,
            SkRect::MakeLTRB(assoc_btn_.right() + 12.0F, y, content.right(), y + 32.0F),
            TextAlign::Left,
            true
        );
    } else if (active_tab_ == Tab::Speed) {
        const float sec2_y = draw_split_sections("Alternative Rate Limits", 104.0F, "Scheduler");
        DrawTextBox(
            canvas, "Alt-Speed Download (KiB/s)", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, half_w, 16.0F)
        );
        DrawTextBox(
            canvas, "Alt-Speed Upload (KiB/s)", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F)
        );
        y += 20.0F;
        alt_dl_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        alt_ul_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, alt_dl_rect_, alt_dl_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, alt_ul_rect_, alt_ul_input_, body_font, palette, cursor_visible);
        y = sec2_y;

        sched_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        sched_enabled_anim_.SetTarget(draft_.alt_speed.schedule_enabled ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, sched_enabled_box_, draft_.alt_speed.schedule_enabled,
            "Enable scheduled Alt-Speed window", body_font, palette, sched_enabled_anim_.current
        );
        y += 40.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool sched_on = draft_.alt_speed.schedule_enabled;
        const ColorRgba sched_label_color = sched_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(
            canvas, "Start (HH:MM)", body_font, sched_label_color,
            SkRect::MakeXYWH(content.left(), y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas, "End (HH:MM)", body_font, sched_label_color,
            SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas, "Schedule days", body_font, sched_label_color,
            SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 16.0F)
        );
        y += 20.0F;
        sched_start_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        sched_end_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        sched_days_btn_ = SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 32.0F);
        DrawSearchInput(
            canvas, sched_start_rect_, sched_start_input_, body_font, palette, cursor_visible, false, sched_on
        );
        DrawSearchInput(
            canvas, sched_end_rect_, sched_end_input_, body_font, palette, cursor_visible, false, sched_on
        );
        DrawDropdownTrigger(
            canvas,
            sched_days_btn_,
            ScheduleDaysLabel(draft_.alt_speed.days),
            body_font,
            palette,
            sched_on && sched_days_btn_.contains(mouse_x_, mouse_y_),
            dropdown_.open && dropdown_.id == 2,
            sched_on
        );
    } else if (active_tab_ == Tab::Automation) {
        DrawGroupBox(canvas, panel_box, "Watch Folders & Completion", body_font, palette);
        DrawTextBox(
            canvas, "Watch folders (.torrent auto-ingest)", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F)
        );
        y += 20.0F;
        watch_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        watch_browse_btn_ = SkRect::MakeXYWH(watch_dir_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, watch_dir_rect_, watch_dir_input_, body_font, palette, cursor_visible);
        DrawToolbarButton(
            canvas, watch_browse_btn_, "Browse", body_font, palette,
            watch_browse_btn_.contains(mouse_x_, mouse_y_), false, true
        );
        y += 38.0F;

        watch_cat_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 188.0F, 32.0F);
        watch_add_btn_ = SkRect::MakeXYWH(watch_cat_rect_.right() + 8.0F, y, 86.0F, 32.0F);
        watch_remove_btn_ = SkRect::MakeXYWH(watch_add_btn_.right() + 8.0F, y, 86.0F, 32.0F);
        DrawSearchInput(canvas, watch_cat_rect_, watch_cat_input_, body_font, palette, cursor_visible);
        DrawToolbarButton(
            canvas, watch_add_btn_, "Add", body_font, palette,
            watch_add_btn_.contains(mouse_x_, mouse_y_) && !watch_dir_input_.text.empty(),
            false, !watch_dir_input_.text.empty()
        );
        DrawToolbarButton(
            canvas, watch_remove_btn_, "Remove", body_font, palette,
            watch_remove_btn_.contains(mouse_x_, mouse_y_) && selected_watch_.has_value(),
            false, selected_watch_.has_value()
        );
        y += 38.0F;

        watch_list_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 108.0F);
        const SkRRect frame = SkRRect::MakeRectXY(watch_list_rect_, 2.0F, 2.0F);
        SkPaint lbg;
        lbg.setColor(ToSkColor(palette.bg_canvas));
        canvas->drawRRect(frame, lbg);
        SkPaint lborder;
        lborder.setAntiAlias(true);
        lborder.setStyle(SkPaint::kStroke_Style);
        lborder.setStrokeWidth(1.0F);
        lborder.setColor(ToSkColor(palette.border_subtle));
        canvas->drawRRect(frame, lborder);
        canvas->save();
        canvas->clipRRect(frame, true);
        if (draft_.watch_folders.empty()) {
            DrawTextBox(
                canvas, "No watch folders configured", body_font, palette.text_muted,
                watch_list_rect_, TextAlign::Center, true
            );
        }
        for (std::size_t i = 0; i < draft_.watch_folders.size() && i < 4U; ++i) {
            const SkRect row = SkRect::MakeXYWH(
                watch_list_rect_.left() + 4.0F,
                watch_list_rect_.top() + 2.0F + static_cast<float>(i) * 26.0F,
                watch_list_rect_.width() - 8.0F,
                24.0F
            );
            if (selected_watch_.has_value() && *selected_watch_ == i) {
                SkPaint sbg;
                sbg.setColor(ToSkColor(palette.bg_selected));
                canvas->drawRRect(SkRRect::MakeRectXY(row, 2.0F, 2.0F), sbg);
            }
            const auto& wf = draft_.watch_folders[i];
            const std::string line = wf.category.empty()
                ? wf.watch_dir.string()
                : (wf.watch_dir.string() + "  [" + wf.category + "]");
            DrawTextBox(
                canvas, line, body_font,
                (selected_watch_.has_value() && *selected_watch_ == i) ? palette.text_on_accent
                                                                       : palette.text_primary,
                SkRect::MakeLTRB(row.left() + 8.0F, row.top(), row.right() - 8.0F, row.bottom()),
                TextAlign::Left, true
            );
        }
        canvas->restore();
        y += 120.0F;

        run_ext_cmd_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        run_ext_cmd_anim_.SetTarget(draft_.completion.run_external_command ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, run_ext_cmd_box_, draft_.completion.run_external_command,
            "Run command on completion (%N %F %D %I %C %L)", body_font, palette, run_ext_cmd_anim_.current
        );
        y += 32.0F;
        ext_cmd_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 32.0F);
        DrawSearchInput(
            canvas, ext_cmd_rect_, ext_cmd_input_, body_font, palette, cursor_visible, false,
            draft_.completion.run_external_command
        );
    } else if (active_tab_ == Tab::Connection) {
        const float sec2_y = draw_split_sections("Port & Bandwidth", 142.0F, "Peer Discovery");
        const float col_w = (content.width() - 16.0F) / 3.0F;
        DrawTextBox(
            canvas,
            "Listen port",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Max down (KiB/s)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Max up (KiB/s)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 16.0F)
        );
        y += 20.0F;

        port_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        dl_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        ul_rect_ = SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 32.0F);
        DrawSearchInput(canvas, port_rect_, port_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, dl_rect_, dl_limit_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, ul_rect_, ul_limit_input_, body_font, palette, cursor_visible);
        y += 46.0F;

        DrawTextBox(
            canvas, "Transport", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
            TextAlign::Left, false
        );
        transport_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(
            canvas,
            transport_btn_,
            TransportModeLabel(draft_.transport_mode),
            body_font,
            palette,
            transport_btn_.contains(mouse_x_, mouse_y_),
            dropdown_.open && dropdown_.id == 3,
            true
        );
        y = sec2_y;

        dht_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        pex_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        y += 32.0F;
        lsd_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        upnp_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);

        dht_anim_.SetTarget(draft_.enable_dht ? 1.0F : 0.0F);
        pex_anim_.SetTarget(draft_.enable_pex ? 1.0F : 0.0F);
        lsd_anim_.SetTarget(draft_.enable_lsd ? 1.0F : 0.0F);
        upnp_anim_.SetTarget(draft_.enable_port_mapping ? 1.0F : 0.0F);

        DrawCheckbox(canvas, dht_box_, draft_.enable_dht, "DHT", body_font, palette, dht_anim_.current);
        DrawCheckbox(
            canvas, pex_box_, draft_.enable_pex, "Peer exchange (PEX)", body_font, palette, pex_anim_.current
        );
        DrawCheckbox(
            canvas, lsd_box_, draft_.enable_lsd, "Local peer discovery", body_font, palette, lsd_anim_.current
        );
        DrawCheckbox(
            canvas, upnp_box_, draft_.enable_port_mapping, "UPnP / NAT-PMP", body_font, palette, upnp_anim_.current
        );
    } else if (active_tab_ == Tab::Queue) {
        const float sec2_y = draw_split_sections("Torrent Queueing", 136.0F, "Seeding Limits");
        queue_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        queue_enabled_anim_.SetTarget(draft_.queue.enabled ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas,
            queue_enabled_box_,
            draft_.queue.enabled,
            "Enable torrent queueing",
            body_font,
            palette,
            queue_enabled_anim_.current
        );
        y += 40.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool q_on = draft_.queue.enabled;
        const ColorRgba q_label_color = q_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(
            canvas,
            "Max active downloads",
            body_font,
            q_label_color,
            SkRect::MakeXYWH(content.left(), y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Max active seeds",
            body_font,
            q_label_color,
            SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Max active total",
            body_font,
            q_label_color,
            SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 16.0F)
        );
        y += 20.0F;
        queue_dl_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        queue_ul_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        queue_total_rect_ = SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 32.0F);
        DrawSearchInput(canvas, queue_dl_rect_, queue_dl_input_, body_font, palette, cursor_visible, false, q_on);
        DrawSearchInput(canvas, queue_ul_rect_, queue_ul_input_, body_font, palette, cursor_visible, false, q_on);
        DrawSearchInput(canvas, queue_total_rect_, queue_total_input_, body_font, palette, cursor_visible, false, q_on);
        y = sec2_y;

        DrawTextBox(
            canvas,
            "Seed ratio limit (0 = unlimited)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, half_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Seed time limit (minutes, 0 = unlimited)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F)
        );
        y += 20.0F;
        seed_ratio_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        seed_time_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, seed_ratio_rect_, seed_ratio_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, seed_time_rect_, seed_time_input_, body_font, palette, cursor_visible);
    } else {
        const float sec2_y = draw_split_sections("Encryption & SOCKS5 Proxy", 248.0F, "IP Filtering");
        DrawTextBox(
            canvas, "Encryption", body_font, palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
            TextAlign::Left, false
        );
        enc_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(
            canvas,
            enc_btn_,
            EncryptionLabel(draft_.encryption),
            body_font,
            palette,
            enc_btn_.contains(mouse_x_, mouse_y_),
            dropdown_.open && dropdown_.id == 4,
            true
        );
        y += 44.0F;

        proxy_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        proxy_leak_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        proxy_enabled_anim_.SetTarget(draft_.proxy.enabled ? 1.0F : 0.0F);
        proxy_leak_anim_.SetTarget(draft_.proxy.strict_leak_guard ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, proxy_enabled_box_, draft_.proxy.enabled, "Use SOCKS5 proxy", body_font, palette, proxy_enabled_anim_.current
        );
        DrawCheckbox(
            canvas, proxy_leak_box_, draft_.proxy.strict_leak_guard, "Strict UDP leak guard", body_font, palette, proxy_leak_anim_.current
        );
        y += 34.0F;

        const float host_w = content.width() - 108.0F;
        const bool proxy_on = draft_.proxy.enabled;
        const ColorRgba proxy_label_color = proxy_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(
            canvas,
            "Proxy host",
            body_font,
            proxy_label_color,
            SkRect::MakeXYWH(content.left(), y, host_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Port",
            body_font,
            proxy_label_color,
            SkRect::MakeXYWH(content.left() + host_w + 8.0F, y, 100.0F, 16.0F)
        );
        y += 18.0F;
        proxy_host_rect_ = SkRect::MakeXYWH(content.left(), y, host_w, 32.0F);
        proxy_port_rect_ = SkRect::MakeXYWH(content.left() + host_w + 8.0F, y, 100.0F, 32.0F);
        DrawSearchInput(
            canvas, proxy_host_rect_, proxy_host_input_, body_font, palette, cursor_visible, false, proxy_on
        );
        DrawSearchInput(
            canvas, proxy_port_rect_, proxy_port_input_, body_font, palette, cursor_visible, false, proxy_on
        );
        y += 38.0F;

        DrawTextBox(
            canvas,
            "Username",
            body_font,
            proxy_label_color,
            SkRect::MakeXYWH(content.left(), y, half_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Password",
            body_font,
            proxy_label_color,
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F)
        );
        y += 18.0F;
        proxy_user_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        proxy_pass_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(
            canvas, proxy_user_rect_, proxy_user_input_, body_font, palette, cursor_visible, false, proxy_on
        );
        DrawMaskedInput(
            canvas, proxy_pass_rect_, proxy_pass_input_, body_font, palette, cursor_visible, proxy_on
        );
        y = sec2_y;

        ip_filter_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        ip_filter_trackers_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        ip_filter_enabled_anim_.SetTarget(draft_.ip_filter.enabled ? 1.0F : 0.0F);
        ip_filter_trackers_anim_.SetTarget(draft_.ip_filter.filter_trackers ? 1.0F : 0.0F);
        DrawCheckbox(
            canvas, ip_filter_enabled_box_, draft_.ip_filter.enabled, "IP blocklist filter", body_font, palette, ip_filter_enabled_anim_.current
        );
        DrawCheckbox(
            canvas, ip_filter_trackers_box_, draft_.ip_filter.filter_trackers, "Filter trackers", body_font, palette, ip_filter_trackers_anim_.current
        );
        y += 32.0F;

        const bool filter_on = draft_.ip_filter.enabled;
        ip_filter_path_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        ip_filter_browse_btn_ = SkRect::MakeXYWH(ip_filter_path_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(
            canvas, ip_filter_path_rect_, ip_filter_path_input_, body_font, palette, cursor_visible, false, filter_on
        );
        DrawToolbarButton(
            canvas,
            ip_filter_browse_btn_,
            "Browse",
            body_font,
            palette,
            filter_on && ip_filter_browse_btn_.contains(mouse_x_, mouse_y_),
            false,
            filter_on
        );
        y += 36.0F;
        const std::string rules_label = ip_filter_rules_ > 0U
            ? std::format("Loaded rules: {}, Banned peers: {}", ip_filter_rules_, draft_.banned_ips.size())
            : std::format("No filter rules, Banned peers: {}", draft_.banned_ips.size());
        DrawTextBox(
            canvas,
            rules_label,
            body_font,
            palette.text_muted,
            SkRect::MakeXYWH(content.left(), y + 4.0F, content.width() - 148.0F, 22.0F)
        );
        clear_banned_btn_ = SkRect::MakeXYWH(content.right() - 140.0F, y, 140.0F, 28.0F);
        DrawToolbarButton(
            canvas,
            clear_banned_btn_,
            "Clear Banned",
            body_font,
            palette,
            clear_banned_btn_.contains(mouse_x_, mouse_y_) && !draft_.banned_ips.empty(),
            false,
            !draft_.banned_ips.empty()
        );
    }

    ok_btn_ = SkRect::MakeXYWH(full.right() - 96.0F, full.bottom() - 30.0F, 96.0F, 28.0F);
    cancel_btn_ = SkRect::MakeXYWH(ok_btn_.left() - 104.0F, full.bottom() - 30.0F, 96.0F, 28.0F);
    DrawToolbarButton(
        canvas,
        cancel_btn_,
        "Cancel",
        body_font,
        palette,
        cancel_btn_.contains(mouse_x_, mouse_y_),
        false,
        true
    );
    DrawToolbarButton(
        canvas,
        ok_btn_,
        "Save",
        body_font,
        palette,
        ok_btn_.contains(mouse_x_, mouse_y_),
        false,
        true,
        true
    );

    if (dropdown_.open) {
        DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, body_font, palette);
    } else if (hovered_tooltip_.has_value()) {
        const auto elapsed = std::chrono::steady_clock::now() - tooltip_hover_since_;
        if (elapsed >= std::chrono::milliseconds(400)) {
            DrawTooltip(
                canvas,
                ToSkRect(hovered_tooltip_->rect),
                win_w_,
                win_h_,
                hovered_tooltip_->text,
                body_font,
                palette,
                1.0F
            );
        }
    }
}

bool SettingsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    hovered_tab_ = HitTestSettingsRail(tab_bar_rect_, x, y);

    std::optional<TooltipZone> next_tip;
    if (!dropdown_.open) {
        for (auto it = tooltip_zones_.rbegin(); it != tooltip_zones_.rend(); ++it) {
            if (it->rect.Contains(x, y)) {
                next_tip = *it;
                break;
            }
        }
    }
    const bool same_tip = next_tip.has_value() && hovered_tooltip_.has_value() &&
        next_tip->text == hovered_tooltip_->text &&
        next_tip->rect.x == hovered_tooltip_->rect.x &&
        next_tip->rect.y == hovered_tooltip_->rect.y;
    if (!same_tip) {
        hovered_tooltip_ = std::move(next_tip);
        if (hovered_tooltip_.has_value()) {
            tooltip_hover_since_ = std::chrono::steady_clock::now();
        }
    }
    return true;
}

CursorShape SettingsDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (dropdown_.open) {
        if (dropdown_.HitTestItem(x, y).has_value() || dropdown_.trigger_rect.Contains(x, y)) {
            return CursorShape::Hand;
        }
        return CursorShape::Arrow;
    }
    const bool inc_on = draft_.storage_staging.use_incomplete_dir;
    const bool sched_on = draft_.alt_speed.schedule_enabled;
    const bool ext_on = draft_.completion.run_external_command;
    const bool q_on = draft_.queue.enabled;
    const bool p_on = draft_.proxy.enabled;
    const bool ip_on = draft_.ip_filter.enabled;
    if (save_rect_.contains(x, y) || (inc_on && inc_dir_rect_.contains(x, y)) ||
        port_rect_.contains(x, y) || dl_rect_.contains(x, y) || ul_rect_.contains(x, y) ||
        alt_dl_rect_.contains(x, y) || alt_ul_rect_.contains(x, y) ||
        (sched_on && (sched_start_rect_.contains(x, y) || sched_end_rect_.contains(x, y))) ||
        watch_dir_rect_.contains(x, y) || watch_cat_rect_.contains(x, y) ||
        (ext_on && ext_cmd_rect_.contains(x, y)) ||
        (q_on && (queue_dl_rect_.contains(x, y) || queue_ul_rect_.contains(x, y) || queue_total_rect_.contains(x, y))) ||
        seed_ratio_rect_.contains(x, y) || seed_time_rect_.contains(x, y) ||
        (p_on && (proxy_host_rect_.contains(x, y) || proxy_port_rect_.contains(x, y) ||
                  proxy_user_rect_.contains(x, y) || proxy_pass_rect_.contains(x, y))) ||
        (ip_on && ip_filter_path_rect_.contains(x, y))) {
        return CursorShape::IBeam;
    }
    if (HitTestSettingsRail(tab_bar_rect_, x, y).has_value() ||
        ok_btn_.contains(x, y) || cancel_btn_.contains(x, y) ||
        browse_btn_.contains(x, y) || (inc_on && inc_browse_btn_.contains(x, y)) ||
        use_inc_dir_box_.contains(x, y) || append_hb_box_.contains(x, y) ||
        notify_complete_box_.contains(x, y) || theme_btn_.contains(x, y) ||
        tray_box_.contains(x, y) || assoc_btn_.contains(x, y) ||
        transport_btn_.contains(x, y) || dht_box_.contains(x, y) || pex_box_.contains(x, y) ||
        lsd_box_.contains(x, y) || upnp_box_.contains(x, y) ||
        sched_enabled_box_.contains(x, y) || (sched_on && sched_days_btn_.contains(x, y)) ||
        watch_browse_btn_.contains(x, y) || watch_add_btn_.contains(x, y) ||
        (selected_watch_.has_value() && watch_remove_btn_.contains(x, y)) ||
        watch_list_rect_.contains(x, y) || run_ext_cmd_box_.contains(x, y) ||
        queue_enabled_box_.contains(x, y) || enc_btn_.contains(x, y) ||
        proxy_enabled_box_.contains(x, y) || proxy_leak_box_.contains(x, y) ||
        ip_filter_enabled_box_.contains(x, y) ||
        (ip_on && (ip_filter_trackers_box_.contains(x, y) || ip_filter_browse_btn_.contains(x, y))) ||
        (!draft_.banned_ips.empty() && clear_banned_btn_.contains(x, y))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool SettingsDialog::OnMouseDown(
    float x,
    float y,
    const std::function<std::optional<std::filesystem::path>()>& pick_folder,
    const std::function<std::optional<std::filesystem::path>()>& pick_filter_file,
    const std::function<bool(bool enable)>& set_associations,
    const std::function<void()>& clear_banned_peers
) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (dropdown_.open) {
        const bool on_same_trigger =
            (dropdown_.id == 1 && theme_btn_.contains(x, y)) ||
            (dropdown_.id == 2 && sched_days_btn_.contains(x, y)) ||
            (dropdown_.id == 3 && transport_btn_.contains(x, y)) ||
            (dropdown_.id == 4 && enc_btn_.contains(x, y));
        if (on_same_trigger) {
            dropdown_.Close();
            return true;
        }
        if (const auto hit = dropdown_.HitTestItem(x, y)) {
            if (dropdown_.id == 1) {
                draft_.theme_mode = static_cast<ThemeMode>(*hit);
                if (draft_.theme_mode == ThemeMode::Dark) draft_.dark_theme = true;
                else if (draft_.theme_mode == ThemeMode::Light) draft_.dark_theme = false;
            } else if (dropdown_.id == 2) {
                draft_.alt_speed.days = static_cast<ScheduleDays>(*hit);
            } else if (dropdown_.id == 3) {
                draft_.transport_mode = static_cast<TransportMode>(*hit);
            } else if (dropdown_.id == 4) {
                draft_.encryption = static_cast<EncryptionPolicy>(*hit);
            }
            dropdown_.Close();
            return true;
        }
        const bool on_other_trigger = theme_btn_.contains(x, y) ||
            (draft_.alt_speed.schedule_enabled && sched_days_btn_.contains(x, y)) ||
            transport_btn_.contains(x, y) || enc_btn_.contains(x, y);
        dropdown_.Close();
        if (!on_other_trigger) {
            return true;
        }
    }

    if (const auto hit_tab = HitTestSettingsRail(tab_bar_rect_, x, y)) {
        dropdown_.Close();
        active_tab_ = static_cast<Tab>(*hit_tab);
        BlurAllInputs();
        return true;
    }

    if (save_rect_.contains(x, y)) {
        BlurAllInputs();
        save_dir_input_.Focus();
        return true;
    }
    if (inc_dir_rect_.contains(x, y)) {
        BlurAllInputs();
        inc_dir_input_.Focus();
        return true;
    }
    if (alt_dl_rect_.contains(x, y)) {
        BlurAllInputs();
        alt_dl_input_.Focus();
        return true;
    }
    if (alt_ul_rect_.contains(x, y)) {
        BlurAllInputs();
        alt_ul_input_.Focus();
        return true;
    }
    if (sched_start_rect_.contains(x, y)) {
        BlurAllInputs();
        sched_start_input_.Focus();
        return true;
    }
    if (sched_end_rect_.contains(x, y)) {
        BlurAllInputs();
        sched_end_input_.Focus();
        return true;
    }
    if (watch_dir_rect_.contains(x, y)) {
        BlurAllInputs();
        watch_dir_input_.Focus();
        return true;
    }
    if (watch_cat_rect_.contains(x, y)) {
        BlurAllInputs();
        watch_cat_input_.Focus();
        return true;
    }
    if (ext_cmd_rect_.contains(x, y)) {
        BlurAllInputs();
        ext_cmd_input_.Focus();
        return true;
    }
    if (port_rect_.contains(x, y)) {
        BlurAllInputs();
        port_input_.Focus();
        return true;
    }
    if (dl_rect_.contains(x, y)) {
        BlurAllInputs();
        dl_limit_input_.Focus();
        return true;
    }
    if (ul_rect_.contains(x, y)) {
        BlurAllInputs();
        ul_limit_input_.Focus();
        return true;
    }
    if (proxy_host_rect_.contains(x, y)) {
        BlurAllInputs();
        proxy_host_input_.Focus();
        return true;
    }
    if (proxy_port_rect_.contains(x, y)) {
        BlurAllInputs();
        proxy_port_input_.Focus();
        return true;
    }
    if (proxy_user_rect_.contains(x, y)) {
        BlurAllInputs();
        proxy_user_input_.Focus();
        return true;
    }
    if (proxy_pass_rect_.contains(x, y)) {
        BlurAllInputs();
        proxy_pass_input_.Focus();
        return true;
    }
    if (ip_filter_path_rect_.contains(x, y)) {
        BlurAllInputs();
        ip_filter_path_input_.Focus();
        return true;
    }
    if (queue_dl_rect_.contains(x, y)) {
        BlurAllInputs();
        queue_dl_input_.Focus();
        return true;
    }
    if (queue_ul_rect_.contains(x, y)) {
        BlurAllInputs();
        queue_ul_input_.Focus();
        return true;
    }
    if (queue_total_rect_.contains(x, y)) {
        BlurAllInputs();
        queue_total_input_.Focus();
        return true;
    }
    if (seed_ratio_rect_.contains(x, y)) {
        BlurAllInputs();
        seed_ratio_input_.Focus();
        return true;
    }
    if (seed_time_rect_.contains(x, y)) {
        BlurAllInputs();
        seed_time_input_.Focus();
        return true;
    }
    if (queue_enabled_box_.contains(x, y)) {
        draft_.queue.enabled = !draft_.queue.enabled;
        return true;
    }
    if (browse_btn_.contains(x, y) && pick_folder) {
        if (auto dir = pick_folder()) {
            save_dir_input_.SetText(dir->string());
        }
        return true;
    }
    if (inc_browse_btn_.contains(x, y) && pick_folder) {
        if (auto dir = pick_folder()) {
            inc_dir_input_.SetText(dir->string());
        }
        return true;
    }
    if (watch_browse_btn_.contains(x, y) && pick_folder) {
        if (auto dir = pick_folder()) {
            watch_dir_input_.SetText(dir->string());
        }
        return true;
    }
    if (watch_add_btn_.contains(x, y) && !watch_dir_input_.text.empty()) {
        draft_.watch_folders.push_back(WatchFolderConfig{
            .watch_dir = std::filesystem::path(watch_dir_input_.text),
            .category = watch_cat_input_.text,
            .save_path = {}
        });
        watch_dir_input_.SetText({});
        watch_cat_input_.SetText({});
        return true;
    }
    if (watch_remove_btn_.contains(x, y) && selected_watch_.has_value() &&
        *selected_watch_ < draft_.watch_folders.size()) {
        draft_.watch_folders.erase(
            draft_.watch_folders.begin() + static_cast<std::ptrdiff_t>(*selected_watch_)
        );
        selected_watch_.reset();
        return true;
    }
    if (watch_list_rect_.contains(x, y)) {
        const auto idx = static_cast<std::size_t>(std::max(0.0F, y - watch_list_rect_.top() - 2.0F) / 26.0F);
        if (idx < draft_.watch_folders.size()) {
            selected_watch_ = idx;
        }
        return true;
    }
    if (use_inc_dir_box_.contains(x, y)) {
        draft_.storage_staging.use_incomplete_dir = !draft_.storage_staging.use_incomplete_dir;
        return true;
    }
    if (append_hb_box_.contains(x, y)) {
        draft_.storage_staging.append_incomplete_ext = !draft_.storage_staging.append_incomplete_ext;
        return true;
    }
    if (notify_complete_box_.contains(x, y)) {
        draft_.completion.notify_on_complete = !draft_.completion.notify_on_complete;
        return true;
    }
    if (sched_enabled_box_.contains(x, y)) {
        draft_.alt_speed.schedule_enabled = !draft_.alt_speed.schedule_enabled;
        return true;
    }
    if (sched_days_btn_.contains(x, y) && draft_.alt_speed.schedule_enabled) {
        BlurAllInputs();
        dropdown_.id = 2;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.alt_speed.days);
        dropdown_.options = {"Every day", "Weekdays", "Weekends"};
        LayoutDropdownPopup(
            dropdown_,
            UiRect{sched_days_btn_.left(), sched_days_btn_.top(), sched_days_btn_.width(), sched_days_btn_.height()},
            win_w_,
            win_h_,
            24.0F,
            sched_days_btn_.width()
        );
        return true;
    }
    if (run_ext_cmd_box_.contains(x, y)) {
        draft_.completion.run_external_command = !draft_.completion.run_external_command;
        return true;
    }
    if (ip_filter_browse_btn_.contains(x, y) && pick_filter_file) {
        if (auto file = pick_filter_file()) {
            ip_filter_path_input_.SetText(file->string());
        }
        return true;
    }
    if (transport_btn_.contains(x, y)) {
        BlurAllInputs();
        dropdown_.id = 3;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.transport_mode);
        dropdown_.options = {"Prefer uTP", "TCP only", "uTP only"};
        LayoutDropdownPopup(
            dropdown_,
            UiRect{transport_btn_.left(), transport_btn_.top(), transport_btn_.width(), transport_btn_.height()},
            win_w_,
            win_h_,
            24.0F,
            transport_btn_.width()
        );
        return true;
    }
    if (enc_btn_.contains(x, y)) {
        BlurAllInputs();
        dropdown_.id = 4;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.encryption);
        dropdown_.options = {"Disabled", "Prefer", "Require"};
        LayoutDropdownPopup(
            dropdown_,
            UiRect{enc_btn_.left(), enc_btn_.top(), enc_btn_.width(), enc_btn_.height()},
            win_w_,
            win_h_,
            24.0F,
            enc_btn_.width()
        );
        return true;
    }
    if (theme_btn_.contains(x, y)) {
        BlurAllInputs();
        dropdown_.id = 1;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.theme_mode);
        dropdown_.options = {"System", "Dark", "Light"};
        LayoutDropdownPopup(
            dropdown_,
            UiRect{theme_btn_.left(), theme_btn_.top(), theme_btn_.width(), theme_btn_.height()},
            win_w_,
            win_h_,
            24.0F,
            theme_btn_.width()
        );
        return true;
    }
    if (dht_box_.contains(x, y)) {
        draft_.enable_dht = !draft_.enable_dht;
        return true;
    }
    if (pex_box_.contains(x, y)) {
        draft_.enable_pex = !draft_.enable_pex;
        return true;
    }
    if (lsd_box_.contains(x, y)) {
        draft_.enable_lsd = !draft_.enable_lsd;
        return true;
    }
    if (upnp_box_.contains(x, y)) {
        draft_.enable_port_mapping = !draft_.enable_port_mapping;
        return true;
    }
    if (tray_box_.contains(x, y)) {
        draft_.close_to_tray = !draft_.close_to_tray;
        return true;
    }
    if (proxy_enabled_box_.contains(x, y)) {
        draft_.proxy.enabled = !draft_.proxy.enabled;
        return true;
    }
    if (proxy_leak_box_.contains(x, y)) {
        draft_.proxy.strict_leak_guard = !draft_.proxy.strict_leak_guard;
        return true;
    }
    if (ip_filter_enabled_box_.contains(x, y)) {
        draft_.ip_filter.enabled = !draft_.ip_filter.enabled;
        return true;
    }
    if (ip_filter_trackers_box_.contains(x, y)) {
        draft_.ip_filter.filter_trackers = !draft_.ip_filter.filter_trackers;
        return true;
    }
    if (assoc_btn_.contains(x, y) && set_associations) {
        associations_registered_ = set_associations(!associations_registered_);
        return true;
    }
    if (clear_banned_btn_.contains(x, y) && !draft_.banned_ips.empty()) {
        draft_.banned_ips.clear();
        if (clear_banned_peers) {
            clear_banned_peers();
        }
        return true;
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        TrySave();
        return true;
    }
    return true;
}

void SettingsDialog::TrySave() {
    draft_.download_dir = save_dir_input_.text.empty()
        ? std::filesystem::path("downloads")
        : std::filesystem::path(save_dir_input_.text);
    draft_.storage_staging.incomplete_dir = std::filesystem::path(inc_dir_input_.text);
    const std::uint64_t p = ParseUintOr(port_input_.text, draft_.listen_port);
    draft_.listen_port = static_cast<std::uint16_t>(std::clamp<std::uint64_t>(p, 1, 65535));
    draft_.download_limit_bps = ParseUintOr(dl_limit_input_.text, 0) * 1024ULL;
    draft_.upload_limit_bps = ParseUintOr(ul_limit_input_.text, 0) * 1024ULL;
    draft_.alt_speed.download_limit_bps = ParseUintOr(alt_dl_input_.text, 256) * 1024ULL;
    draft_.alt_speed.upload_limit_bps = ParseUintOr(alt_ul_input_.text, 64) * 1024ULL;
    draft_.alt_speed.start_minute = ParseHhMmOr(sched_start_input_.text, draft_.alt_speed.start_minute);
    draft_.alt_speed.end_minute = ParseHhMmOr(sched_end_input_.text, draft_.alt_speed.end_minute);
    draft_.completion.command_template = ext_cmd_input_.text;

    draft_.proxy.host = proxy_host_input_.text;
    const std::uint64_t pp = ParseUintOr(proxy_port_input_.text, draft_.proxy.port);
    draft_.proxy.port = static_cast<std::uint16_t>(std::clamp<std::uint64_t>(pp, 1, 65535));
    draft_.proxy.username = proxy_user_input_.text;
    draft_.proxy.password = proxy_pass_input_.text;

    draft_.ip_filter.file_path = std::filesystem::path(ip_filter_path_input_.text);

    draft_.queue.max_active_downloads = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_dl_input_.text, 3), 1, 100)
    );
    draft_.queue.max_active_seeds = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_ul_input_.text, 3), 1, 100)
    );
    draft_.queue.max_active_total = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_total_input_.text, 5), 1, 200)
    );
    if (!seed_ratio_input_.text.empty()) {
        double ratio = 0.0;
        const auto [ptr, ec] = std::from_chars(
            seed_ratio_input_.text.data(),
            seed_ratio_input_.text.data() + seed_ratio_input_.text.size(),
            ratio
        );
        if (ec == std::errc() && ratio >= 0.0) {
            draft_.seed_ratio_limit = ratio;
        }
    } else {
        draft_.seed_ratio_limit = 0.0;
    }
    draft_.seed_time_limit_minutes = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(ParseUintOr(seed_time_input_.text, 0), 525600U)
    );

    result_ = draft_;
    Close();
}

bool SettingsDialog::OnKeyDown(
    std::uint32_t vk,
    bool ctrl,
    bool shift,
    const std::function<std::string()>& get_clipboard
) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        TrySave();
        return true;
    }
    if (vk == VK_TAB) {
        std::vector<TextInputState*> fields;
        if (active_tab_ == Tab::General) {
            fields = {&save_dir_input_, &inc_dir_input_};
        } else if (active_tab_ == Tab::Connection) {
            fields = {&port_input_, &dl_limit_input_, &ul_limit_input_};
        } else if (active_tab_ == Tab::Speed) {
            fields = {&alt_dl_input_, &alt_ul_input_, &sched_start_input_, &sched_end_input_};
        } else if (active_tab_ == Tab::Automation) {
            fields = {&watch_dir_input_, &watch_cat_input_, &ext_cmd_input_};
        } else if (active_tab_ == Tab::Queue) {
            fields = {
                &queue_dl_input_,
                &queue_ul_input_,
                &queue_total_input_,
                &seed_ratio_input_,
                &seed_time_input_
            };
        } else {
            fields = {
                &proxy_host_input_,
                &proxy_port_input_,
                &proxy_user_input_,
                &proxy_pass_input_,
                &ip_filter_path_input_
            };
        }
        std::size_t cur = 0;
        bool found = false;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i]->focused) {
                cur = i;
                found = true;
            }
            fields[i]->Blur();
        }
        const std::size_t next = !found
            ? 0
            : (shift ? (cur + fields.size() - 1U) % fields.size() : (cur + 1U) % fields.size());
        fields[next]->Focus(true);
        return true;
    }
    TextInputState* active = FocusedInput();
    if (active == nullptr) {
        return true;
    }
    if (ctrl && vk == 'V' && get_clipboard) {
        active->InsertText(get_clipboard());
    } else if (ctrl && vk == 'A') {
        active->SelectAll();
    } else if (vk == VK_BACK) {
        active->Backspace();
    } else if (vk == VK_DELETE) {
        active->DeleteForward();
    } else if (vk == VK_LEFT) {
        active->MoveLeft(shift);
    } else if (vk == VK_RIGHT) {
        active->MoveRight(shift);
    } else if (vk == VK_HOME) {
        active->MoveHome(shift);
    } else if (vk == VK_END) {
        active->MoveEnd(shift);
    }
    return true;
}

bool SettingsDialog::OnChar(std::uint32_t codepoint) {
    if (!open_) {
        return false;
    }
    if (TextInputState* active = FocusedInput(); active != nullptr) {
        active->InsertChar(codepoint);
    }
    return true;
}

std::optional<SessionSettings> SettingsDialog::TakeSavedSettings() {
    auto out = std::move(result_);
    result_.reset();
    return out;
}

bool SettingsDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = false;
    active |= tab_indicator_anim_.Step(dt_sec, animations_enabled);
    for (auto& a : tab_hover_anims_) {
        active |= a.Step(dt_sec, animations_enabled);
    }
    active |= dht_anim_.Step(dt_sec, animations_enabled);
    active |= pex_anim_.Step(dt_sec, animations_enabled);
    active |= lsd_anim_.Step(dt_sec, animations_enabled);
    active |= upnp_anim_.Step(dt_sec, animations_enabled);
    active |= tray_anim_.Step(dt_sec, animations_enabled);
    active |= proxy_enabled_anim_.Step(dt_sec, animations_enabled);
    active |= proxy_leak_anim_.Step(dt_sec, animations_enabled);
    active |= ip_filter_enabled_anim_.Step(dt_sec, animations_enabled);
    active |= ip_filter_trackers_anim_.Step(dt_sec, animations_enabled);
    active |= queue_enabled_anim_.Step(dt_sec, animations_enabled);
    active |= use_inc_dir_anim_.Step(dt_sec, animations_enabled);
    active |= append_hb_anim_.Step(dt_sec, animations_enabled);
    active |= notify_complete_anim_.Step(dt_sec, animations_enabled);
    active |= sched_enabled_anim_.Step(dt_sec, animations_enabled);
    active |= run_ext_cmd_anim_.Step(dt_sec, animations_enabled);
    return active;
}

bool SettingsDialog::IsAnimating() const noexcept {
    return tab_indicator_anim_.IsActive() ||
           std::any_of(tab_hover_anims_.begin(), tab_hover_anims_.end(), [](const auto& a) {
               return a.IsActive();
           }) ||
           dht_anim_.IsActive() || pex_anim_.IsActive() || lsd_anim_.IsActive() ||
           upnp_anim_.IsActive() || tray_anim_.IsActive() ||
           proxy_enabled_anim_.IsActive() || proxy_leak_anim_.IsActive() ||
           ip_filter_enabled_anim_.IsActive() || ip_filter_trackers_anim_.IsActive() ||
           queue_enabled_anim_.IsActive() || use_inc_dir_anim_.IsActive() ||
           append_hb_anim_.IsActive() || notify_complete_anim_.IsActive() ||
           sched_enabled_anim_.IsActive() || run_ext_cmd_anim_.IsActive();
}

TextInputState* SettingsDialog::FocusedInput() noexcept {
    const std::array<TextInputState*, 22> all{
        &save_dir_input_,
        &inc_dir_input_,
        &port_input_,
        &dl_limit_input_,
        &ul_limit_input_,
        &alt_dl_input_,
        &alt_ul_input_,
        &sched_start_input_,
        &sched_end_input_,
        &watch_dir_input_,
        &watch_cat_input_,
        &ext_cmd_input_,
        &proxy_host_input_,
        &proxy_port_input_,
        &proxy_user_input_,
        &proxy_pass_input_,
        &ip_filter_path_input_,
        &queue_dl_input_,
        &queue_ul_input_,
        &queue_total_input_,
        &seed_ratio_input_,
        &seed_time_input_
    };
    for (TextInputState* input : all) {
        if (input->focused) {
            return input;
        }
    }
    return nullptr;
}

} // namespace harbour
