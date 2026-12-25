#include "ui/dialogs/settings_dialog.hpp"

#include "ui/layout/table_model.hpp"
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

void DrawMaskedInput(SkCanvas* canvas, SkRect rect, TextInputState& state, const SkFont& font,
                     const ThemePalette& palette, bool cursor_visible, bool enabled = true) {
    TextInputState masked = state;
    masked.text.assign(state.text.size(), '*');
    DrawSearchInput(canvas, rect, masked, font, palette, cursor_visible, false, enabled);
    state.scroll_x = masked.scroll_x;
}

} // namespace
void SettingsDialog::DrawActiveTab(SkCanvas* canvas, SkRect panel_box, SkRect content,
                                   const DialogFonts& fonts, const ThemePalette& palette,
                                   bool cursor_visible) {
    auto draw_split_sections = [&](std::string_view top_title, float top_h,
                                   std::string_view bot_title) {
        const SkRect top_box =
            SkRect::MakeXYWH(panel_box.left(), panel_box.top(), panel_box.width(), top_h);
        const SkRect bot_box = SkRect::MakeLTRB(panel_box.left(), top_box.bottom() + 10.0F,
                                                panel_box.right(), panel_box.bottom());
        DrawGroupBox(canvas, top_box, top_title, fonts.small, palette);
        DrawGroupBox(canvas, bot_box, bot_title, fonts.small, palette);
        return bot_box.top() + 20.0F;
    };

    save_rect_ = SkRect::MakeEmpty();
    browse_btn_ = SkRect::MakeEmpty();
    use_inc_dir_box_ = SkRect::MakeEmpty();
    inc_dir_rect_ = SkRect::MakeEmpty();
    inc_browse_btn_ = SkRect::MakeEmpty();
    append_hb_box_ = SkRect::MakeEmpty();
    default_auto_tmm_box_ = SkRect::MakeEmpty();
    notify_complete_box_ = SkRect::MakeEmpty();
    auto_start_box_ = SkRect::MakeEmpty();
    clipboard_box_ = SkRect::MakeEmpty();
    check_updates_box_ = SkRect::MakeEmpty();
    prevent_sleep_box_ = SkRect::MakeEmpty();
    port_rect_ = SkRect::MakeEmpty();
    dl_rect_ = SkRect::MakeEmpty();
    ul_rect_ = SkRect::MakeEmpty();
    transport_btn_ = SkRect::MakeEmpty();
    bind_iface_btn_ = SkRect::MakeEmpty();
    enc_btn_ = SkRect::MakeEmpty();
    anonymous_mode_box_ = SkRect::MakeEmpty();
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
    pause_on_complete_box_ = SkRect::MakeEmpty();
    seed_limit_action_btn_ = SkRect::MakeEmpty();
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
        DrawTextBox(canvas, "Download folder", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width(), 14.0F));
        y += 16.0F;
        save_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 26.0F);
        browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 8.0F, y, 88.0F, 26.0F);
        DrawSearchInput(canvas, save_rect_, save_dir_input_, fonts.body, palette, cursor_visible);
        DrawToolbarButton(canvas, browse_btn_, "Browse", fonts.body, palette,
                          browse_btn_.contains(mouse_x_, mouse_y_), false, true);
        y += 34.0F;

        use_inc_dir_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        use_inc_dir_anim_.SetTarget(draft_.storage_staging.use_incomplete_dir ? 1.0F : 0.0F);
        DrawCheckbox(canvas, use_inc_dir_box_, draft_.storage_staging.use_incomplete_dir,
                     "Use incomplete folder", fonts.body, palette, use_inc_dir_anim_.current);
        append_hb_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        append_hb_anim_.SetTarget(draft_.storage_staging.append_incomplete_ext ? 1.0F : 0.0F);
        DrawCheckbox(canvas, append_hb_box_, draft_.storage_staging.append_incomplete_ext,
                     "Append .!hb extension", fonts.body, palette, append_hb_anim_.current);
        y += 28.0F;

        inc_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 26.0F);
        inc_browse_btn_ = SkRect::MakeXYWH(inc_dir_rect_.right() + 8.0F, y, 88.0F, 26.0F);
        const bool inc_enabled = draft_.storage_staging.use_incomplete_dir;
        DrawSearchInput(canvas, inc_dir_rect_, inc_dir_input_, fonts.body, palette, cursor_visible,
                        false, inc_enabled);
        DrawToolbarButton(canvas, inc_browse_btn_, "Browse", fonts.body, palette,
                          inc_enabled && inc_browse_btn_.contains(mouse_x_, mouse_y_), false,
                          inc_enabled);
        y += 32.0F;
        default_auto_tmm_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        default_auto_tmm_anim_.SetTarget(draft_.default_auto_tmm ? 1.0F : 0.0F);
        DrawCheckbox(canvas, default_auto_tmm_box_, draft_.default_auto_tmm, "Default Auto-TMM",
                     fonts.body, palette, default_auto_tmm_anim_.current);
        preallocate_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        preallocate_anim_.SetTarget(draft_.storage_staging.preallocate_files ? 1.0F : 0.0F);
        DrawCheckbox(canvas, preallocate_box_, draft_.storage_staging.preallocate_files,
                     "Preallocate disk space", fonts.body, palette, preallocate_anim_.current);

        y = sec2_y;
        DrawTextBox(canvas, "Theme", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 26.0F),
                    TextAlign::Left, false);
        theme_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 26.0F);
        DrawDropdownTrigger(canvas, theme_btn_, ThemeModeLabel(draft_.theme_mode), fonts.body,
                            palette, theme_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 1, true);
        tooltip_zones_.push_back(TooltipZone{
            UiRect{theme_btn_.left(), theme_btn_.top(), theme_btn_.width(), theme_btn_.height()},
            "Choose application color theme"});
        y += 34.0F;
        notify_complete_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        notify_complete_anim_.SetTarget(draft_.completion.notify_on_complete ? 1.0F : 0.0F);
        DrawCheckbox(canvas, notify_complete_box_, draft_.completion.notify_on_complete,
                     "Notify on completion", fonts.body, palette, notify_complete_anim_.current);
        tray_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        tray_anim_.SetTarget(draft_.close_to_tray ? 1.0F : 0.0F);
        DrawCheckbox(canvas, tray_box_, draft_.close_to_tray, "Close to system tray", fonts.body,
                     palette, tray_anim_.current);
        y += 28.0F;
        auto_start_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        auto_start_anim_.SetTarget(auto_start_ ? 1.0F : 0.0F);
        DrawCheckbox(canvas, auto_start_box_, auto_start_, "Start Harbour with Windows", fonts.body,
                     palette, auto_start_anim_.current);
        clipboard_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        clipboard_anim_.SetTarget(draft_.clipboard_magnet_watcher ? 1.0F : 0.0F);
        DrawCheckbox(canvas, clipboard_box_, draft_.clipboard_magnet_watcher,
                     "Watch clipboard for magnet links", fonts.body, palette,
                     clipboard_anim_.current);
        y += 28.0F;
        prevent_sleep_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        prevent_sleep_anim_.SetTarget(draft_.prevent_sleep_while_downloading ? 1.0F : 0.0F);
        DrawCheckbox(canvas, prevent_sleep_box_, draft_.prevent_sleep_while_downloading,
                     "Prevent sleep while downloading", fonts.body, palette,
                     prevent_sleep_anim_.current);
        check_updates_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        check_updates_anim_.SetTarget(draft_.check_for_updates_on_startup ? 1.0F : 0.0F);
        DrawCheckbox(canvas, check_updates_box_, draft_.check_for_updates_on_startup,
                     "Check for updates on startup", fonts.body, palette,
                     check_updates_anim_.current);
        y += 30.0F;

        assoc_btn_ = SkRect::MakeXYWH(content.left(), y, 250.0F, 26.0F);
        DrawToolbarButton(canvas, assoc_btn_,
                          associations_registered_ ? "Unregister .torrent & magnet links"
                                                   : "Register .torrent & magnet links",
                          fonts.body, palette, assoc_btn_.contains(mouse_x_, mouse_y_), false,
                          true);
        DrawTextBox(canvas, associations_registered_ ? "Registered (user)" : "Not registered",
                    fonts.small,
                    associations_registered_ ? palette.status_seeding : palette.text_secondary,
                    SkRect::MakeLTRB(assoc_btn_.right() + 12.0F, y, content.right(), y + 26.0F),
                    TextAlign::Left, true);
    } else if (active_tab_ == Tab::Speed) {
        const float sec2_y = draw_split_sections("Alternative Rate Limits", 92.0F, "Scheduler");
        DrawTextBox(canvas, "Alt-Speed Download (KiB/s)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, half_w, 14.0F));
        DrawTextBox(canvas, "Alt-Speed Upload (KiB/s)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 14.0F));
        y += 16.0F;
        alt_dl_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 26.0F);
        alt_ul_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 26.0F);
        DrawSearchInput(canvas, alt_dl_rect_, alt_dl_input_, fonts.body, palette, cursor_visible);
        DrawSearchInput(canvas, alt_ul_rect_, alt_ul_input_, fonts.body, palette, cursor_visible);
        y = sec2_y;

        sched_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 22.0F);
        sched_enabled_anim_.SetTarget(draft_.alt_speed.schedule_enabled ? 1.0F : 0.0F);
        DrawCheckbox(canvas, sched_enabled_box_, draft_.alt_speed.schedule_enabled,
                     "Enable scheduled Alt-Speed window", fonts.body, palette,
                     sched_enabled_anim_.current);
        y += 30.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool sched_on = draft_.alt_speed.schedule_enabled;
        const ColorRgba sched_label_color = sched_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Start (HH:MM)", fonts.small, sched_label_color,
                    SkRect::MakeXYWH(content.left(), y, col_w, 14.0F));
        DrawTextBox(canvas, "End (HH:MM)", fonts.small, sched_label_color,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 14.0F));
        DrawTextBox(canvas, "Schedule days", fonts.small, sched_label_color,
                    SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 14.0F));
        y += 16.0F;
        sched_start_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 26.0F);
        sched_end_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 26.0F);
        sched_days_btn_ = SkRect::MakeXYWH(content.left() + (col_w + 8.0F) * 2.0F, y, col_w, 26.0F);
        DrawSearchInput(canvas, sched_start_rect_, sched_start_input_, fonts.body, palette,
                        cursor_visible, false, sched_on);
        DrawSearchInput(canvas, sched_end_rect_, sched_end_input_, fonts.body, palette,
                        cursor_visible, false, sched_on);
        DrawDropdownTrigger(canvas, sched_days_btn_, ScheduleDaysLabel(draft_.alt_speed.days),
                            fonts.body, palette,
                            sched_on && sched_days_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 2, sched_on);
    } else if (active_tab_ == Tab::Automation) {
        DrawGroupBox(canvas, panel_box, "Watch Folders & Completion", fonts.small, palette);
        DrawTextBox(canvas, "Watch folders (.torrent auto-ingest)", fonts.small,
                    palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width(), 14.0F));
        y += 16.0F;
        watch_dir_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 26.0F);
        watch_browse_btn_ = SkRect::MakeXYWH(watch_dir_rect_.right() + 8.0F, y, 88.0F, 26.0F);
        DrawSearchInput(canvas, watch_dir_rect_, watch_dir_input_, fonts.body, palette,
                        cursor_visible);
        DrawToolbarButton(canvas, watch_browse_btn_, "Browse", fonts.body, palette,
                          watch_browse_btn_.contains(mouse_x_, mouse_y_), false, true);
        y += 32.0F;

        watch_cat_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 188.0F, 26.0F);
        watch_add_btn_ = SkRect::MakeXYWH(watch_cat_rect_.right() + 8.0F, y, 86.0F, 26.0F);
        watch_remove_btn_ = SkRect::MakeXYWH(watch_add_btn_.right() + 8.0F, y, 86.0F, 26.0F);
        DrawSearchInput(canvas, watch_cat_rect_, watch_cat_input_, fonts.body, palette,
                        cursor_visible);
        DrawToolbarButton(canvas, watch_add_btn_, "Add", fonts.body, palette,
                          watch_add_btn_.contains(mouse_x_, mouse_y_) &&
                              !watch_dir_input_.text.empty(),
                          false, !watch_dir_input_.text.empty());
        DrawToolbarButton(canvas, watch_remove_btn_, "Remove", fonts.body, palette,
                          watch_remove_btn_.contains(mouse_x_, mouse_y_) &&
                              selected_watch_.has_value(),
                          false, selected_watch_.has_value());
        y += 34.0F;

        const SkRect outer_list = SkRect::MakeXYWH(content.left(), y, content.width(), 114.0F);
        DrawInsetListFrame(canvas, outer_list, palette);

        constexpr float kHdrH = 22.0F;
        const SkRect hdr_rect =
            SkRect::MakeLTRB(outer_list.left() + 1.0F, outer_list.top() + 1.0F,
                             outer_list.right() - 1.0F, outer_list.top() + 1.0F + kHdrH);
        SkPaint hdr_bg;
        hdr_bg.setColor(ToSkColor(palette.bg_sidebar));
        canvas->drawRect(hdr_rect, hdr_bg);
        SkPaint hdr_line;
        hdr_line.setColor(ToSkColor(palette.border_subtle));
        canvas->drawLine(hdr_rect.left(), hdr_rect.bottom(), hdr_rect.right(), hdr_rect.bottom(),
                         hdr_line);
        DrawTextBox(canvas, "Watch Folder", fonts.small, palette.text_secondary,
                    SkRect::MakeLTRB(hdr_rect.left() + 8.0F, hdr_rect.top(),
                                     hdr_rect.right() - 8.0F, hdr_rect.bottom()),
                    TextAlign::Left, true);

        watch_list_rect_ = SkRect::MakeLTRB(outer_list.left() + 1.0F, hdr_rect.bottom(),
                                            outer_list.right() - 1.0F, outer_list.bottom() - 1.0F);
        constexpr float kWatchRowH = 22.0F;
        watch_scroll_.SetBounds(static_cast<float>(draft_.watch_folders.size()) * kWatchRowH,
                                watch_list_rect_.height());
        const auto vis_watch =
            ComputeVisibleRows(draft_.watch_folders.size(), kWatchRowH, watch_scroll_.offset_y,
                               watch_list_rect_.height());
        canvas->save();
        canvas->clipRect(watch_list_rect_);
        if (draft_.watch_folders.empty()) {
            DrawTextBox(canvas, "No watch folders configured", fonts.body, palette.text_muted,
                        watch_list_rect_, TextAlign::Center, true);
        }
        const float sb_inset = watch_scroll_.ScrollbarInset(10.0F);
        for (std::size_t i = vis_watch.first; i < vis_watch.last_exclusive; ++i) {
            const float ry = watch_list_rect_.top() + static_cast<float>(i) * kWatchRowH -
                             watch_scroll_.offset_y;
            const SkRect row =
                SkRect::MakeXYWH(watch_list_rect_.left(), ry, watch_list_rect_.width(), kWatchRowH);
            const bool is_sel = selected_watch_.has_value() && *selected_watch_ == i;
            if (is_sel) {
                SkPaint sbg;
                sbg.setColor(ToSkColor(palette.bg_selected));
                canvas->drawRect(row, sbg);
            } else if (row.contains(mouse_x_, mouse_y_)) {
                SkPaint hbg;
                hbg.setColor(ToSkColor(palette.bg_elevated));
                canvas->drawRect(row, hbg);
            }
            const auto& wf = draft_.watch_folders[i];
            const std::string line = wf.category.empty()
                                         ? wf.watch_dir.string()
                                         : (wf.watch_dir.string() + "  [" + wf.category + "]");
            DrawTextBox(canvas, line, fonts.body,
                        (selected_watch_.has_value() && *selected_watch_ == i)
                            ? palette.text_on_accent
                            : palette.text_primary,
                        SkRect::MakeLTRB(row.left() + 8.0F, row.top(),
                                         row.right() - 8.0F - sb_inset, row.bottom()),
                        TextAlign::Left, true);
        }
        DrawScrollbar(canvas, watch_list_rect_, watch_scroll_, mouse_x_, mouse_y_, palette);
        canvas->restore();
        y = outer_list.bottom() + 12.0F;

        run_ext_cmd_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 22.0F);
        run_ext_cmd_anim_.SetTarget(draft_.completion.run_external_command ? 1.0F : 0.0F);
        DrawCheckbox(canvas, run_ext_cmd_box_, draft_.completion.run_external_command,
                     "Run command on completion (%N %F %D %I %C %L)", fonts.body, palette,
                     run_ext_cmd_anim_.current);
        y += 26.0F;
        ext_cmd_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 26.0F);
        DrawSearchInput(canvas, ext_cmd_rect_, ext_cmd_input_, fonts.body, palette, cursor_visible,
                        false, draft_.completion.run_external_command);
    } else if (active_tab_ == Tab::Connection) {
        const float sec2_y = draw_split_sections("Port & Bandwidth", 174.0F, "Peer Discovery");
        const float col_w = (content.width() - 16.0F) / 3.0F;
        DrawTextBox(canvas, "Listen port", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, col_w, 14.0F));
        DrawTextBox(canvas, "Max down (KiB/s)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 14.0F));
        DrawTextBox(canvas, "Max up (KiB/s)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 14.0F));
        y += 16.0F;

        port_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 26.0F);
        dl_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 26.0F);
        ul_rect_ = SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 26.0F);
        DrawSearchInput(canvas, port_rect_, port_input_, fonts.body, palette, cursor_visible);
        DrawSearchInput(canvas, dl_rect_, dl_limit_input_, fonts.body, palette, cursor_visible);
        DrawSearchInput(canvas, ul_rect_, ul_limit_input_, fonts.body, palette, cursor_visible);
        y += 34.0F;

        DrawTextBox(canvas, "Transport", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 190.0F, 26.0F),
                    TextAlign::Left, false);
        transport_btn_ = SkRect::MakeXYWH(content.right() - 180.0F, y, 180.0F, 26.0F);
        DrawDropdownTrigger(canvas, transport_btn_, TransportModeLabel(draft_.transport_mode),
                            fonts.body, palette, transport_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 3, true);
        y += 34.0F;

        DrawTextBox(canvas, "Network interface", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, content.width() - 250.0F, 26.0F),
                    TextAlign::Left, false);
        std::string_view iface_label = "Any interface";
        for (std::size_t i = 0; i < iface_names_.size() && i < iface_labels_.size(); ++i) {
            if (iface_names_[i] == draft_.bind_interface) {
                iface_label = iface_labels_[i];
                break;
            }
        }
        bind_iface_btn_ = SkRect::MakeXYWH(content.right() - 240.0F, y, 240.0F, 26.0F);
        DrawDropdownTrigger(canvas, bind_iface_btn_, iface_label, fonts.body, palette,
                            bind_iface_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 5, true);
        tooltip_zones_.push_back(TooltipZone{
            UiRect{bind_iface_btn_.left(), bind_iface_btn_.top(), bind_iface_btn_.width(),
                   bind_iface_btn_.height()},
            "Bind all sockets to a specific VPN/network adapter with automatic kill-switch"});
        if (!draft_.bind_interface.empty()) {
            DrawTextBox(canvas, "Kill-switch active; LSD & UPnP disabled while bound", fonts.small,
                        palette.text_warning,
                        SkRect::MakeXYWH(content.left(), y + 28.0F, content.width(), 16.0F));
        }
        y = sec2_y;

        dht_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        pex_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        y += 28.0F;
        lsd_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        upnp_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);

        dht_anim_.SetTarget(draft_.enable_dht ? 1.0F : 0.0F);
        pex_anim_.SetTarget(draft_.enable_pex ? 1.0F : 0.0F);
        lsd_anim_.SetTarget(draft_.enable_lsd ? 1.0F : 0.0F);
        upnp_anim_.SetTarget(draft_.enable_port_mapping ? 1.0F : 0.0F);

        DrawCheckbox(canvas, dht_box_, draft_.enable_dht, "DHT", fonts.body, palette,
                     dht_anim_.current);
        DrawCheckbox(canvas, pex_box_, draft_.enable_pex, "Peer exchange (PEX)", fonts.body,
                     palette, pex_anim_.current);
        DrawCheckbox(canvas, lsd_box_, draft_.enable_lsd, "Local peer discovery", fonts.body,
                     palette, lsd_anim_.current);
        DrawCheckbox(canvas, upnp_box_, draft_.enable_port_mapping, "UPnP / NAT-PMP", fonts.body,
                     palette, upnp_anim_.current);
    } else if (active_tab_ == Tab::Queue) {
        const float sec2_y = draw_split_sections("Torrent Queueing", 118.0F, "Seeding Limits");
        queue_enabled_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 22.0F);
        queue_enabled_anim_.SetTarget(draft_.queue.enabled ? 1.0F : 0.0F);
        DrawCheckbox(canvas, queue_enabled_box_, draft_.queue.enabled, "Enable torrent queueing",
                     fonts.body, palette, queue_enabled_anim_.current);
        y += 30.0F;

        const float col_w = (content.width() - 16.0F) / 3.0F;
        const bool q_on = draft_.queue.enabled;
        const ColorRgba q_label_color = q_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Max active downloads", fonts.small, q_label_color,
                    SkRect::MakeXYWH(content.left(), y, col_w, 14.0F));
        DrawTextBox(canvas, "Max active seeds", fonts.small, q_label_color,
                    SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 14.0F));
        DrawTextBox(canvas, "Max active total", fonts.small, q_label_color,
                    SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 14.0F));
        y += 16.0F;
        queue_dl_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 26.0F);
        queue_ul_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 26.0F);
        queue_total_rect_ =
            SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 26.0F);
        DrawSearchInput(canvas, queue_dl_rect_, queue_dl_input_, fonts.body, palette,
                        cursor_visible, false, q_on);
        DrawSearchInput(canvas, queue_ul_rect_, queue_ul_input_, fonts.body, palette,
                        cursor_visible, false, q_on);
        DrawSearchInput(canvas, queue_total_rect_, queue_total_input_, fonts.body, palette,
                        cursor_visible, false, q_on);
        y = sec2_y;

        DrawTextBox(canvas, "Seed ratio limit (0 = unlimited)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, half_w, 14.0F));
        DrawTextBox(canvas, "Seed time limit (minutes, 0 = unlimited)", fonts.small,
                    palette.text_secondary,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 14.0F));
        y += 16.0F;
        seed_ratio_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 26.0F);
        seed_time_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 26.0F);
        DrawSearchInput(canvas, seed_ratio_rect_, seed_ratio_input_, fonts.body, palette,
                        cursor_visible);
        DrawSearchInput(canvas, seed_time_rect_, seed_time_input_, fonts.body, palette,
                        cursor_visible);
        y += 34.0F;
        pause_on_complete_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 22.0F);
        DrawCheckbox(canvas, pause_on_complete_box_, draft_.pause_on_complete,
                     "Pause when completed (do not seed)", fonts.body, palette);
        y += 30.0F;
        DrawTextBox(canvas, "When seeding limit is reached", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, half_w, 26.0F));
        seed_limit_action_btn_ = SkRect::MakeXYWH(content.right() - half_w, y, half_w, 26.0F);
        const auto action = draft_.seed_limit_action == SeedLimitAction::RemoveTorrent
                                ? "Remove torrent (keep files)"
                                : "Pause torrent";
        DrawDropdownTrigger(canvas, seed_limit_action_btn_, action, fonts.body, palette,
                            seed_limit_action_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 7);
    } else if (active_tab_ == Tab::Privacy) {
        const float sec2_y = draw_split_sections("Encryption & Proxy", 224.0F, "IP Filtering");
        DrawTextBox(canvas, "Encryption", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y, 82.0F, 26.0F), TextAlign::Left, false);
        enc_btn_ = SkRect::MakeXYWH(content.left() + 86.0F, y, half_w - 86.0F, 26.0F);
        DrawDropdownTrigger(canvas, enc_btn_, EncryptionLabel(draft_.encryption), fonts.body,
                            palette, enc_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 4, true);
        anonymous_mode_box_ =
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y + 2.0F, half_w, 22.0F);
        anonymous_mode_anim_.SetTarget(draft_.anonymous_mode ? 1.0F : 0.0F);
        DrawCheckbox(canvas, anonymous_mode_box_, draft_.anonymous_mode, "Anonymous mode",
                     fonts.body, palette, anonymous_mode_anim_.current);
        tooltip_zones_.push_back(TooltipZone{
            UiRect{anonymous_mode_box_.left(), anonymous_mode_box_.top(),
                   anonymous_mode_box_.width(), anonymous_mode_box_.height()},
            "Strip client ID, BEP 10 version/port, HTTP User-Agent, LSD, and UPnP/NAT-PMP"});
        y += 34.0F;

        proxy_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        proxy_leak_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        proxy_enabled_anim_.SetTarget(draft_.proxy.enabled ? 1.0F : 0.0F);
        proxy_leak_anim_.SetTarget(draft_.proxy.strict_leak_guard ? 1.0F : 0.0F);
        DrawCheckbox(canvas, proxy_enabled_box_, draft_.proxy.enabled, "Enable proxy", fonts.body,
                     palette, proxy_enabled_anim_.current);
        DrawCheckbox(canvas, proxy_leak_box_, draft_.proxy.strict_leak_guard, "Strict leak guard",
                     fonts.body, palette, proxy_leak_anim_.current);
        y += 28.0F;

        const bool proxy_on = draft_.proxy.enabled;
        constexpr float kTypeW = 136.0F;
        constexpr float kPortW = 88.0F;
        const float host_w = content.width() - kTypeW - kPortW - 16.0F;
        const ColorRgba proxy_label_color = proxy_on ? palette.text_secondary : palette.text_muted;
        DrawTextBox(canvas, "Proxy type", fonts.small, proxy_label_color,
                    SkRect::MakeXYWH(content.left(), y, kTypeW, 14.0F));
        DrawTextBox(canvas, "Proxy host", fonts.small, proxy_label_color,
                    SkRect::MakeXYWH(content.left() + kTypeW + 8.0F, y, host_w, 14.0F));
        DrawTextBox(
            canvas, "Port", fonts.small, proxy_label_color,
            SkRect::MakeXYWH(content.left() + kTypeW + 8.0F + host_w + 8.0F, y, kPortW, 14.0F));
        y += 16.0F;
        proxy_type_btn_ = SkRect::MakeXYWH(content.left(), y, kTypeW, 26.0F);
        proxy_host_rect_ = SkRect::MakeXYWH(content.left() + kTypeW + 8.0F, y, host_w, 26.0F);
        proxy_port_rect_ =
            SkRect::MakeXYWH(content.left() + kTypeW + 8.0F + host_w + 8.0F, y, kPortW, 26.0F);
        const std::string_view proxy_type_label =
            (draft_.proxy.type == ProxyType::Http) ? "HTTP" : "SOCKS5";
        DrawDropdownTrigger(canvas, proxy_type_btn_, proxy_type_label, fonts.body, palette,
                            proxy_on && proxy_type_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 6, proxy_on);
        DrawSearchInput(canvas, proxy_host_rect_, proxy_host_input_, fonts.body, palette,
                        cursor_visible, false, proxy_on);
        DrawSearchInput(canvas, proxy_port_rect_, proxy_port_input_, fonts.body, palette,
                        cursor_visible, false, proxy_on);
        y += 32.0F;

        DrawTextBox(canvas, "Username", fonts.small, proxy_label_color,
                    SkRect::MakeXYWH(content.left(), y, half_w, 14.0F));
        DrawTextBox(canvas, "Password", fonts.small, proxy_label_color,
                    SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 14.0F));
        y += 16.0F;
        proxy_user_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 26.0F);
        proxy_pass_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 26.0F);
        DrawSearchInput(canvas, proxy_user_rect_, proxy_user_input_, fonts.body, palette,
                        cursor_visible, false, proxy_on);
        DrawMaskedInput(canvas, proxy_pass_rect_, proxy_pass_input_, fonts.body, palette,
                        cursor_visible, proxy_on);
        if (proxy_on && draft_.proxy.type == ProxyType::Http && !draft_.proxy.strict_leak_guard) {
            DrawTextBox(canvas,
                        "DHT, uTP, LSD and UPnP connect directly (not proxied) with an HTTP proxy.",
                        fonts.small, palette.text_secondary,
                        SkRect::MakeXYWH(content.left(), y + 29.0F, content.width(), 16.0F),
                        TextAlign::Left, true);
        }
        y = sec2_y;

        ip_filter_enabled_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 22.0F);
        ip_filter_trackers_box_ =
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 22.0F);
        ip_filter_enabled_anim_.SetTarget(draft_.ip_filter.enabled ? 1.0F : 0.0F);
        ip_filter_trackers_anim_.SetTarget(draft_.ip_filter.filter_trackers ? 1.0F : 0.0F);
        DrawCheckbox(canvas, ip_filter_enabled_box_, draft_.ip_filter.enabled,
                     "IP blocklist filter", fonts.body, palette, ip_filter_enabled_anim_.current);
        DrawCheckbox(canvas, ip_filter_trackers_box_, draft_.ip_filter.filter_trackers,
                     "Filter trackers", fonts.body, palette, ip_filter_trackers_anim_.current);
        y += 28.0F;

        const bool filter_on = draft_.ip_filter.enabled;
        ip_filter_path_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 26.0F);
        ip_filter_browse_btn_ =
            SkRect::MakeXYWH(ip_filter_path_rect_.right() + 8.0F, y, 88.0F, 26.0F);
        DrawSearchInput(canvas, ip_filter_path_rect_, ip_filter_path_input_, fonts.body, palette,
                        cursor_visible, false, filter_on);
        DrawToolbarButton(canvas, ip_filter_browse_btn_, "Browse", fonts.body, palette,
                          filter_on && ip_filter_browse_btn_.contains(mouse_x_, mouse_y_), false,
                          filter_on);
        y += 34.0F;
        const std::string rules_label =
            ip_filter_rules_ > 0U
                ? std::format("Loaded rules: {}, Banned peers: {}", ip_filter_rules_,
                              draft_.banned_ips.size())
                : std::format("No filter rules, Banned peers: {}", draft_.banned_ips.size());
        DrawTextBox(canvas, rules_label, fonts.small, palette.text_muted,
                    SkRect::MakeXYWH(content.left(), y + 2.0F, content.width() - 148.0F, 22.0F));
        clear_banned_btn_ = SkRect::MakeXYWH(content.right() - 140.0F, y, 140.0F, 26.0F);
        DrawToolbarButton(canvas, clear_banned_btn_, "Clear Banned", fonts.body, palette,
                          clear_banned_btn_.contains(mouse_x_, mouse_y_) &&
                              !draft_.banned_ips.empty(),
                          false, !draft_.banned_ips.empty());
    }
}

} // namespace harbour
