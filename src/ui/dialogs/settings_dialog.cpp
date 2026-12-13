#include "ui/dialogs/settings_dialog.hpp"

#include "include/core/SkRRect.h"
#include "platform/network_interface.hpp"
#include "ui/widgets/widgets.hpp"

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

constexpr std::array<std::string_view, 7> kSettingsTabs{"General",    "Connection", "Speed",
                                                        "Automation", "Queue",      "Privacy",
                                                        "Remote"};

[[nodiscard]] std::string FormatMinuteHhMm(std::uint16_t min_of_day) {
    const std::uint16_t clamped = std::min<std::uint16_t>(min_of_day, 1439U);
    return std::format("{:02d}:{:02d}", clamped / 60U, clamped % 60U);
}

} // namespace

void SettingsDialog::Open(const SessionSettings& current, bool associations_registered,
                          std::size_t ip_filter_rules) {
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
    web_api_host_input_.SetText(current.web_api.bind_host.empty() ? "127.0.0.1"
                                                                  : current.web_api.bind_host);
    web_api_host_input_.placeholder = "127.0.0.1";
    web_api_port_input_.SetText(std::to_string(current.web_api.port));
    web_api_port_input_.placeholder = "8080";
    web_api_token_input_.SetText(current.web_api.api_token);
    web_api_token_input_.placeholder = "Auto-generated if empty";
    BlurAllInputs();

    result_.reset();
    iface_names_.clear();
    iface_labels_.clear();
    iface_names_.emplace_back();
    iface_labels_.emplace_back("Any interface");
    bool found_saved_iface = current.bind_interface.empty();
    for (const auto& iface : EnumerateNetworkInterfaces()) {
        std::string label = iface.name;
        if (iface.ipv4.has_value()) {
            label += " (" + iface.ipv4->ToString() + ")";
        } else if (iface.ipv6.has_value()) {
            label += " (" + iface.ipv6->ToString() + ")";
        }
        if (!iface.is_up) {
            label += " [down]";
        }
        if (iface.name == current.bind_interface) {
            found_saved_iface = true;
        }
        iface_names_.push_back(iface.name);
        iface_labels_.push_back(std::move(label));
    }
    if (!found_saved_iface) {
        iface_names_.push_back(current.bind_interface);
        iface_labels_.push_back(current.bind_interface + " (offline)");
    }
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
    default_auto_tmm_anim_.Snap(draft_.default_auto_tmm ? 1.0F : 0.0F);
    notify_complete_anim_.Snap(draft_.completion.notify_on_complete ? 1.0F : 0.0F);
    prevent_sleep_anim_.Snap(draft_.prevent_sleep_while_downloading ? 1.0F : 0.0F);
    sched_enabled_anim_.Snap(draft_.alt_speed.schedule_enabled ? 1.0F : 0.0F);
    run_ext_cmd_anim_.Snap(draft_.completion.run_external_command ? 1.0F : 0.0F);
    web_api_enabled_anim_.Snap(draft_.web_api.enabled ? 1.0F : 0.0F);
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
    web_api_host_input_.Blur();
    web_api_port_input_.Blur();
    web_api_token_input_.Blur();
}

void SettingsDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                          const ThemePalette& palette, bool cursor_visible) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;
    input_font_ = fonts.body;
    tooltip_zones_.clear();

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    tab_bar_rect_ = SkRect::MakeLTRB(body.left(), body.top(), body.left() + kRailW, body.bottom());
    SkPaint rail_bg;
    rail_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(tab_bar_rect_, rail_bg);

    static constexpr std::array<IconId, 7> kRailIcons{IconId::Settings,    IconId::Globe,
                                                      IconId::SpeedLimit,  IconId::Folder,
                                                      IconId::ArrowUpDown, IconId::Shield,
                                                      IconId::Activity};
    const std::array<ColorRgba, 7> kRailColors{palette.icon_blue,   palette.icon_teal,
                                               palette.icon_green,  palette.icon_orange,
                                               palette.icon_purple, palette.icon_red,
                                               palette.icon_blue};

    const std::size_t tab_idx = static_cast<std::size_t>(active_tab_);
    for (std::size_t i = 0; i < kSettingsTabs.size(); ++i) {
        const SkRect row = SkRect::MakeXYWH(tab_bar_rect_.left(),
                                            tab_bar_rect_.top() + static_cast<float>(i) * kRailRowH,
                                            tab_bar_rect_.width(), kRailRowH);
        const bool active = (i == tab_idx);
        const bool hov = (hovered_tab_.has_value() && *hovered_tab_ == i);
        if (active || hov) {
            SkPaint rbg;
            rbg.setColor(ToSkColor(active ? palette.bg_selected : palette.bg_elevated));
            canvas->drawRect(row, rbg);
        }
        const SkRect ico = SkRect::MakeXYWH(row.centerX() - 10.0F, row.top() + 8.0F, 20.0F, 20.0F);
        DrawIcon(canvas, kRailIcons[i], ico, active ? palette.text_on_accent : kRailColors[i],
                 1.7F);
        DrawTextBox(
            canvas, kSettingsTabs[i], fonts.small,
            active ? palette.text_on_accent : palette.text_primary,
            SkRect::MakeXYWH(row.left() + 2.0F, ico.bottom() + 4.0F, row.width() - 4.0F, 16.0F),
            TextAlign::Center, true);
        static constexpr std::array<std::string_view, 7> kRailTips{
            "General — Download folders, theme, and tray",
            "Connection — Port, speed limits, transport, and discovery",
            "Speed — Alternative speed limits and schedule",
            "Automation — Watch folders and completion hook",
            "Queue — Active download/seed limits and ratio",
            "Privacy — Encryption, SOCKS5 proxy, and IP blocklist",
            "Remote — Embedded Web UI and HTTP/JSON API"};
        tooltip_zones_.push_back(TooltipZone{
            UiRect{row.left(), row.top(), row.width(), row.height()}, std::string(kRailTips[i])});
    }

    SkPaint rail_border;
    rail_border.setStyle(SkPaint::kStroke_Style);
    rail_border.setStrokeWidth(1.0F);
    rail_border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRect(tab_bar_rect_.makeInset(0.5F, 0.5F), rail_border);

    const SkRect panel_box =
        SkRect::MakeLTRB(tab_bar_rect_.right() + 10.0F, body.top(), body.right(), body.bottom());
    const SkRect content = SkRect::MakeLTRB(panel_box.left() + 12.0F, panel_box.top() + 20.0F,
                                            panel_box.right() - 12.0F, panel_box.bottom() - 8.0F);

    DrawActiveTab(canvas, panel_box, content, fonts, palette, cursor_visible);

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);
    const auto [cancel_r, ok_r] = ComputeDialogFooterButtons(win_w, win_h);
    cancel_btn_ = ToSkRect(cancel_r);
    ok_btn_ = ToSkRect(ok_r);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts.body, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true);
    DrawToolbarButton(canvas, ok_btn_, "Save", fonts.body, palette,
                      ok_btn_.contains(mouse_x_, mouse_y_), false, true, true);

    if (dropdown_.open) {
        DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
    } else if (hovered_tooltip_.has_value()) {
        const auto elapsed = std::chrono::steady_clock::now() - tooltip_hover_since_;
        if (elapsed >= std::chrono::milliseconds(400)) {
            DrawTooltip(canvas, ToSkRect(hovered_tooltip_->rect), win_w_, win_h_,
                        hovered_tooltip_->text, fonts.small, palette, 1.0F);
        }
    }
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
    active |= default_auto_tmm_anim_.Step(dt_sec, animations_enabled);
    active |= notify_complete_anim_.Step(dt_sec, animations_enabled);
    active |= prevent_sleep_anim_.Step(dt_sec, animations_enabled);
    active |= sched_enabled_anim_.Step(dt_sec, animations_enabled);
    active |= run_ext_cmd_anim_.Step(dt_sec, animations_enabled);
    active |= web_api_enabled_anim_.Step(dt_sec, animations_enabled);
    return active;
}

bool SettingsDialog::IsAnimating() const noexcept {
    return tab_indicator_anim_.IsActive() ||
           std::any_of(tab_hover_anims_.begin(), tab_hover_anims_.end(),
                       [](const auto& a) { return a.IsActive(); }) ||
           dht_anim_.IsActive() || pex_anim_.IsActive() || lsd_anim_.IsActive() ||
           upnp_anim_.IsActive() || tray_anim_.IsActive() || proxy_enabled_anim_.IsActive() ||
           proxy_leak_anim_.IsActive() || ip_filter_enabled_anim_.IsActive() ||
           ip_filter_trackers_anim_.IsActive() || queue_enabled_anim_.IsActive() ||
           use_inc_dir_anim_.IsActive() || append_hb_anim_.IsActive() ||
           notify_complete_anim_.IsActive() || prevent_sleep_anim_.IsActive() ||
           default_auto_tmm_anim_.IsActive() || sched_enabled_anim_.IsActive() ||
           run_ext_cmd_anim_.IsActive() || web_api_enabled_anim_.IsActive();
}

} // namespace harbour
