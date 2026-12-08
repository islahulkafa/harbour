#include "ui/dialogs/settings_dialog.hpp"

#include "include/core/SkRRect.h"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <format>

namespace harbour {

namespace {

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

void DrawMaskedInput(SkCanvas* canvas, SkRect rect, const TextInputState& state, const SkFont& font,
                     const ThemePalette& palette, bool cursor_visible, bool enabled = true) {
    TextInputState masked = state;
    masked.text.assign(state.text.size(), '*');
    DrawSearchInput(canvas, rect, masked, font, palette, cursor_visible, false, enabled);
}

} // namespace
void SettingsDialog::DrawActiveTab(SkCanvas* canvas, SkRect panel_box, SkRect content,
                                   const SkFont& body_font, const ThemePalette& palette,
                                   bool cursor_visible) {
    auto draw_split_sections = [&](std::string_view top_title, float top_h,
                                   std::string_view bot_title) {
        const SkRect top_box =
            SkRect::MakeXYWH(panel_box.left(), panel_box.top(), panel_box.width(), top_h);
        const SkRect bot_box = SkRect::MakeLTRB(panel_box.left(), top_box.bottom() + 10.0F,
                                                panel_box.right(), panel_box.bottom());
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
        const float sec2_y =
            draw_split_sections("Saving Management", 190.0F, "Interface & Integration");
        DrawTextBox(canvas, "Download folder", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
        y += 20.0F;
        save_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, save_rect_, save_dir_input_, body_font, palette, cursor_visible);
        DrawToolbarButton(canvas, browse_btn_, "Browse", body_font, palette,
                          browse_btn_.contains(mouse_x_, mouse_y_), false, true);
        y += 40.0F;

        use_inc_dir_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 26.0F);
        use_inc_dir_anim_.SetTarget(draft_.storage_staging.use_incomplete_dir ? 1.0F : 0.0F);
        DrawCheckbox(canvas, use_inc_dir_box_, draft_.storage_staging.use_incomplete_dir,
                     "Use incomplete folder", body_font, palette, use_inc_dir_anim_.current);
        append_hb_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 26.0F);
        append_hb_anim_.SetTarget(draft_.storage_staging.append_incomplete_ext ? 1.0F : 0.0F);
        DrawCheckbox(canvas, append_hb_box_, draft_.storage_staging.append_incomplete_ext,
                     "Append .!hb extension", body_font, palette, append_hb_anim_.current);
        y += 32.0F;

        inc_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        inc_browse_btn_ = SkRect::MakeXYWH(inc_dir_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        const bool inc_enabled = draft_.storage_staging.use_incomplete_dir;
        DrawSearchInput(canvas, inc_dir_rect_, inc_dir_input_, body_font, palette, cursor_visible,
                        false, inc_enabled);
        DrawToolbarButton(canvas, inc_browse_btn_, "Browse", body_font, palette,
                          inc_enabled && inc_browse_btn_.contains(mouse_x_, mouse_y_), false,
                          inc_enabled);

        y = sec2_y;
        DrawTextBox(canvas, "Theme", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
                    TextAlign::Left, false);
        theme_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(canvas, theme_btn_, ThemeModeLabel(draft_.theme_mode), body_font,
                            palette, theme_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 1, true);
        tooltip_zones_.push_back(TooltipZone{
            UiRect{theme_btn_.left(), theme_btn_.top(), theme_btn_.width(), theme_btn_.height()},
            "Choose application color theme"});
        y += 42.0F;
        notify_complete_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        notify_complete_anim_.SetTarget(draft_.completion.notify_on_complete ? 1.0F : 0.0F);
        DrawCheckbox(canvas, notify_complete_box_, draft_.completion.notify_on_complete,
                     "Notify on completion", body_font, palette, notify_complete_anim_.current);
        tray_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        tray_anim_.SetTarget(draft_.close_to_tray ? 1.0F : 0.0F);
        DrawCheckbox(canvas, tray_box_, draft_.close_to_tray, "Close to system tray", body_font,
                     palette, tray_anim_.current);
        y += 40.0F;

        assoc_btn_ = SkRect::MakeXYWH(content.left(), y, 250.0F, 32.0F);
        DrawToolbarButton(canvas, assoc_btn_,
                          associations_registered_ ? "Unregister .torrent & magnet links"
                                                   : "Register .torrent & magnet links",
                          body_font, palette, assoc_btn_.contains(mouse_x_, mouse_y_), false, true);
        DrawTextBox(canvas, associations_registered_ ? "Registered (user)" : "Not registered",
                    body_font,
                    associations_registered_ ? palette.status_seeding : palette.text_secondary,
                    SkRect::MakeLTRB(assoc_btn_.right() + 12.0F, y, content.right(), y + 32.0F),
                    TextAlign::Left, true);
    } else if (active_tab_ == Tab::Speed) {
        const float sec2_y = draw_split_sections("Alternative Rate Limits", 104.0F, "Scheduler");
        DrawTextBox(canvas, "Alt-Speed Download (KiB/s)", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, half_w, 16.0F));
        DrawTextBox(canvas, "Alt-Speed Upload (KiB/s)", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F));
        y += 20.0F;
        alt_dl_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        alt_ul_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, alt_dl_rect_, alt_dl_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, alt_ul_rect_, alt_ul_input_, body_font, palette, cursor_visible);
        y = sec2_y;

        sched_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        sched_enabled_anim_.SetTarget(draft_.alt_speed.schedule_enabled ? 1.0F : 0.0F);
        DrawCheckbox(canvas, sched_enabled_box_, draft_.alt_speed.schedule_enabled,
                     "Enable scheduled Alt-Speed window", body_font, palette,
                     sched_enabled_anim_.current);
        y += 40.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool sched_on = draft_.alt_speed.schedule_enabled;
        const ColorRgba sched_label_color = sched_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Start (HH:MM)", body_font, sched_label_color,
                    SkRect::MakeXYWH(content.left(), y, col_w, 16.0F));
        DrawTextBox(canvas, "End (HH:MM)", body_font, sched_label_color,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F));
        DrawTextBox(canvas, "Schedule days", body_font, sched_label_color,
                    SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 16.0F));
        y += 20.0F;
        sched_start_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        sched_end_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        sched_days_btn_ = SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 32.0F);
        DrawSearchInput(canvas, sched_start_rect_, sched_start_input_, body_font, palette,
                        cursor_visible, false, sched_on);
        DrawSearchInput(canvas, sched_end_rect_, sched_end_input_, body_font, palette,
                        cursor_visible, false, sched_on);
        DrawDropdownTrigger(canvas, sched_days_btn_, ScheduleDaysLabel(draft_.alt_speed.days),
                            body_font, palette,
                            sched_on && sched_days_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 2, sched_on);
    } else if (active_tab_ == Tab::Automation) {
        DrawGroupBox(canvas, panel_box, "Watch Folders & Completion", body_font, palette);
        DrawTextBox(canvas, "Watch folders (.torrent auto-ingest)", body_font,
                    palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
        y += 20.0F;
        watch_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        watch_browse_btn_ = SkRect::MakeXYWH(watch_dir_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, watch_dir_rect_, watch_dir_input_, body_font, palette,
                        cursor_visible);
        DrawToolbarButton(canvas, watch_browse_btn_, "Browse", body_font, palette,
                          watch_browse_btn_.contains(mouse_x_, mouse_y_), false, true);
        y += 38.0F;

        watch_cat_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 188.0F, 32.0F);
        watch_add_btn_ = SkRect::MakeXYWH(watch_cat_rect_.right() + 8.0F, y, 86.0F, 32.0F);
        watch_remove_btn_ = SkRect::MakeXYWH(watch_add_btn_.right() + 8.0F, y, 86.0F, 32.0F);
        DrawSearchInput(canvas, watch_cat_rect_, watch_cat_input_, body_font, palette,
                        cursor_visible);
        DrawToolbarButton(canvas, watch_add_btn_, "Add", body_font, palette,
                          watch_add_btn_.contains(mouse_x_, mouse_y_) &&
                              !watch_dir_input_.text.empty(),
                          false, !watch_dir_input_.text.empty());
        DrawToolbarButton(canvas, watch_remove_btn_, "Remove", body_font, palette,
                          watch_remove_btn_.contains(mouse_x_, mouse_y_) &&
                              selected_watch_.has_value(),
                          false, selected_watch_.has_value());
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
            DrawTextBox(canvas, "No watch folders configured", body_font, palette.text_muted,
                        watch_list_rect_, TextAlign::Center, true);
        }
        for (std::size_t i = 0; i < draft_.watch_folders.size() && i < 4U; ++i) {
            const SkRect row =
                SkRect::MakeXYWH(watch_list_rect_.left() + 4.0F,
                                 watch_list_rect_.top() + 2.0F + static_cast<float>(i) * 26.0F,
                                 watch_list_rect_.width() - 8.0F, 24.0F);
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
                TextAlign::Left, true);
        }
        canvas->restore();
        y += 120.0F;

        run_ext_cmd_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        run_ext_cmd_anim_.SetTarget(draft_.completion.run_external_command ? 1.0F : 0.0F);
        DrawCheckbox(canvas, run_ext_cmd_box_, draft_.completion.run_external_command,
                     "Run command on completion (%N %F %D %I %C %L)", body_font, palette,
                     run_ext_cmd_anim_.current);
        y += 32.0F;
        ext_cmd_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 32.0F);
        DrawSearchInput(canvas, ext_cmd_rect_, ext_cmd_input_, body_font, palette, cursor_visible,
                        false, draft_.completion.run_external_command);
    } else if (active_tab_ == Tab::Connection) {
        const float sec2_y = draw_split_sections("Port & Bandwidth", 142.0F, "Peer Discovery");
        const float col_w = (content.width() - 16.0F) / 3.0F;
        DrawTextBox(canvas, "Listen port", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, col_w, 16.0F));
        DrawTextBox(canvas, "Max down (KiB/s)", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F));
        DrawTextBox(canvas, "Max up (KiB/s)", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 16.0F));
        y += 20.0F;

        port_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        dl_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        ul_rect_ = SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 32.0F);
        DrawSearchInput(canvas, port_rect_, port_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, dl_rect_, dl_limit_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, ul_rect_, ul_limit_input_, body_font, palette, cursor_visible);
        y += 46.0F;

        DrawTextBox(canvas, "Transport", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
                    TextAlign::Left, false);
        transport_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(canvas, transport_btn_, TransportModeLabel(draft_.transport_mode),
                            body_font, palette, transport_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 3, true);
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

        DrawCheckbox(canvas, dht_box_, draft_.enable_dht, "DHT", body_font, palette,
                     dht_anim_.current);
        DrawCheckbox(canvas, pex_box_, draft_.enable_pex, "Peer exchange (PEX)", body_font, palette,
                     pex_anim_.current);
        DrawCheckbox(canvas, lsd_box_, draft_.enable_lsd, "Local peer discovery", body_font,
                     palette, lsd_anim_.current);
        DrawCheckbox(canvas, upnp_box_, draft_.enable_port_mapping, "UPnP / NAT-PMP", body_font,
                     palette, upnp_anim_.current);
    } else if (active_tab_ == Tab::Queue) {
        const float sec2_y = draw_split_sections("Torrent Queueing", 136.0F, "Seeding Limits");
        queue_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);
        queue_enabled_anim_.SetTarget(draft_.queue.enabled ? 1.0F : 0.0F);
        DrawCheckbox(canvas, queue_enabled_box_, draft_.queue.enabled, "Enable torrent queueing",
                     body_font, palette, queue_enabled_anim_.current);
        y += 40.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool q_on = draft_.queue.enabled;
        const ColorRgba q_label_color = q_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Max active downloads", body_font, q_label_color,
                    SkRect::MakeXYWH(content.left(), y, col_w, 16.0F));
        DrawTextBox(canvas, "Max active seeds", body_font, q_label_color,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F));
        DrawTextBox(canvas, "Max active total", body_font, q_label_color,
                    SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 16.0F));
        y += 20.0F;
        queue_dl_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
        queue_ul_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
        queue_total_rect_ =
            SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 32.0F);
        DrawSearchInput(canvas, queue_dl_rect_, queue_dl_input_, body_font, palette, cursor_visible,
                        false, q_on);
        DrawSearchInput(canvas, queue_ul_rect_, queue_ul_input_, body_font, palette, cursor_visible,
                        false, q_on);
        DrawSearchInput(canvas, queue_total_rect_, queue_total_input_, body_font, palette,
                        cursor_visible, false, q_on);
        y = sec2_y;

        DrawTextBox(canvas, "Seed ratio limit (0 = unlimited)", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, half_w, 16.0F));
        DrawTextBox(canvas, "Seed time limit (minutes, 0 = unlimited)", body_font,
                    palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F));
        y += 20.0F;
        seed_ratio_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        seed_time_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, seed_ratio_rect_, seed_ratio_input_, body_font, palette,
                        cursor_visible);
        DrawSearchInput(canvas, seed_time_rect_, seed_time_input_, body_font, palette,
                        cursor_visible);
    } else {
        const float sec2_y =
            draw_split_sections("Encryption & SOCKS5 Proxy", 248.0F, "IP Filtering");
        DrawTextBox(canvas, "Encryption", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 32.0F),
                    TextAlign::Left, false);
        enc_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 32.0F);
        DrawDropdownTrigger(canvas, enc_btn_, EncryptionLabel(draft_.encryption), body_font,
                            palette, enc_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 4, true);
        y += 44.0F;

        proxy_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        proxy_leak_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        proxy_enabled_anim_.SetTarget(draft_.proxy.enabled ? 1.0F : 0.0F);
        proxy_leak_anim_.SetTarget(draft_.proxy.strict_leak_guard ? 1.0F : 0.0F);
        DrawCheckbox(canvas, proxy_enabled_box_, draft_.proxy.enabled, "Use SOCKS5 proxy",
                     body_font, palette, proxy_enabled_anim_.current);
        DrawCheckbox(canvas, proxy_leak_box_, draft_.proxy.strict_leak_guard,
                     "Strict UDP leak guard", body_font, palette, proxy_leak_anim_.current);
        y += 34.0F;

        const float host_w = content.width() - 108.0F;
        const bool proxy_on = draft_.proxy.enabled;
        const ColorRgba proxy_label_color = proxy_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Proxy host", body_font, proxy_label_color,
                    SkRect::MakeXYWH(content.left(), y, host_w, 16.0F));
        DrawTextBox(canvas, "Port", body_font, proxy_label_color,
                    SkRect::MakeXYWH(content.left() + host_w + 8.0F, y, 100.0F, 16.0F));
        y += 18.0F;
        proxy_host_rect_ = SkRect::MakeXYWH(content.left(), y, host_w, 32.0F);
        proxy_port_rect_ = SkRect::MakeXYWH(content.left() + host_w + 8.0F, y, 100.0F, 32.0F);
        DrawSearchInput(canvas, proxy_host_rect_, proxy_host_input_, body_font, palette,
                        cursor_visible, false, proxy_on);
        DrawSearchInput(canvas, proxy_port_rect_, proxy_port_input_, body_font, palette,
                        cursor_visible, false, proxy_on);
        y += 38.0F;

        DrawTextBox(canvas, "Username", body_font, proxy_label_color,
                    SkRect::MakeXYWH(content.left(), y, half_w, 16.0F));
        DrawTextBox(canvas, "Password", body_font, proxy_label_color,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F));
        y += 18.0F;
        proxy_user_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        proxy_pass_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, proxy_user_rect_, proxy_user_input_, body_font, palette,
                        cursor_visible, false, proxy_on);
        DrawMaskedInput(canvas, proxy_pass_rect_, proxy_pass_input_, body_font, palette,
                        cursor_visible, proxy_on);
        y = sec2_y;

        ip_filter_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
        ip_filter_trackers_box_ =
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
        ip_filter_enabled_anim_.SetTarget(draft_.ip_filter.enabled ? 1.0F : 0.0F);
        ip_filter_trackers_anim_.SetTarget(draft_.ip_filter.filter_trackers ? 1.0F : 0.0F);
        DrawCheckbox(canvas, ip_filter_enabled_box_, draft_.ip_filter.enabled,
                     "IP blocklist filter", body_font, palette, ip_filter_enabled_anim_.current);
        DrawCheckbox(canvas, ip_filter_trackers_box_, draft_.ip_filter.filter_trackers,
                     "Filter trackers", body_font, palette, ip_filter_trackers_anim_.current);
        y += 32.0F;

        const bool filter_on = draft_.ip_filter.enabled;
        ip_filter_path_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        ip_filter_browse_btn_ =
            SkRect::MakeXYWH(ip_filter_path_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, ip_filter_path_rect_, ip_filter_path_input_, body_font, palette,
                        cursor_visible, false, filter_on);
        DrawToolbarButton(canvas, ip_filter_browse_btn_, "Browse", body_font, palette,
                          filter_on && ip_filter_browse_btn_.contains(mouse_x_, mouse_y_), false,
                          filter_on);
        y += 36.0F;
        const std::string rules_label =
            ip_filter_rules_ > 0U
                ? std::format("Loaded rules: {}, Banned peers: {}", ip_filter_rules_,
                              draft_.banned_ips.size())
                : std::format("No filter rules, Banned peers: {}", draft_.banned_ips.size());
        DrawTextBox(canvas, rules_label, body_font, palette.text_muted,
                    SkRect::MakeXYWH(content.left(), y + 4.0F, content.width() - 148.0F, 22.0F));
        clear_banned_btn_ = SkRect::MakeXYWH(content.right() - 140.0F, y, 140.0F, 28.0F);
        DrawToolbarButton(canvas, clear_banned_btn_, "Clear Banned", body_font, palette,
                          clear_banned_btn_.contains(mouse_x_, mouse_y_) &&
                              !draft_.banned_ips.empty(),
                          false, !draft_.banned_ips.empty());
    }
}

} // namespace harbour
