#include "ui/dialogs/settings_dialog.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

constexpr std::array<std::string_view, 6> kSettingsTabs{"General",    "Connection", "Speed",
                                                        "Automation", "Queue",      "Privacy"};
constexpr float kRailPadTop = 0.0F;

[[nodiscard]] std::optional<std::size_t> HitTestSettingsRail(SkRect rail, float x,
                                                             float y) noexcept {
    if (!rail.contains(x, y)) {
        return std::nullopt;
    }
    const float rel_y = y - (rail.top() + kRailPadTop);
    if (rel_y < 0.0F) {
        return std::nullopt;
    }
    const auto idx = static_cast<std::size_t>(rel_y / SettingsDialog::kRailRowH);
    if (idx >= kSettingsTabs.size()) {
        return std::nullopt;
    }
    return idx;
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
    if (e1 != std::errc{} || p1 != text.data() + colon || e2 != std::errc{} ||
        p2 != text.data() + text.size() || hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        return fallback;
    }
    return static_cast<std::uint16_t>(hh * 60 + mm);
}

[[nodiscard]] std::uint64_t ParseUintOr(std::string_view text, std::uint64_t fallback) noexcept {
    if (text.empty()) {
        return fallback;
    }
    std::uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    return (ec == std::errc() && ptr == text.data() + text.size()) ? val : fallback;
}

} // namespace

bool SettingsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    hovered_tooltip_.reset();
    tooltip_changed_ = false;
    for (const auto& [inp, r] : std::array<std::pair<TextInputState*, SkRect>, 21>{
             {{&save_dir_input_, save_rect_},
              {&inc_dir_input_, inc_dir_rect_},
              {&port_input_, port_rect_},
              {&dl_limit_input_, dl_rect_},
              {&ul_limit_input_, ul_rect_},
              {&alt_dl_input_, alt_dl_rect_},
              {&alt_ul_input_, alt_ul_rect_},
              {&sched_start_input_, sched_start_rect_},
              {&sched_end_input_, sched_end_rect_},
              {&watch_dir_input_, watch_dir_rect_},
              {&watch_cat_input_, watch_cat_rect_},
              {&ext_cmd_input_, ext_cmd_rect_},
              {&proxy_host_input_, proxy_host_rect_},
              {&proxy_port_input_, proxy_port_rect_},
              {&proxy_user_input_, proxy_user_rect_},
              {&ip_filter_path_input_, ip_filter_path_rect_},
              {&queue_dl_input_, queue_dl_rect_},
              {&queue_ul_input_, queue_ul_rect_},
              {&queue_total_input_, queue_total_rect_},
              {&seed_ratio_input_, seed_ratio_rect_},
              {&seed_time_input_, seed_time_rect_}}}) {
        if (inp->mouse_selecting && HandleTextInputMouseMove(*inp, r, input_font_, x)) {
            return true;
        }
    }
    if (watch_scroll_.scrollbar_dragging) {
        watch_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(UiRect{
                                              watch_list_rect_.left(), watch_list_rect_.top(),
                                              watch_list_rect_.width(), watch_list_rect_.height()}),
                                          y);
        return true;
    }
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
        tooltip_changed_ = true;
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
        (q_on && (queue_dl_rect_.contains(x, y) || queue_ul_rect_.contains(x, y) ||
                  queue_total_rect_.contains(x, y))) ||
        seed_ratio_rect_.contains(x, y) || seed_time_rect_.contains(x, y) ||
        (p_on && (proxy_host_rect_.contains(x, y) || proxy_port_rect_.contains(x, y) ||
                  proxy_user_rect_.contains(x, y) || proxy_pass_rect_.contains(x, y))) ||
        (ip_on && ip_filter_path_rect_.contains(x, y))) {
        return CursorShape::IBeam;
    }
    if (HitTestSettingsRail(tab_bar_rect_, x, y).has_value() || ok_btn_.contains(x, y) ||
        cancel_btn_.contains(x, y) || browse_btn_.contains(x, y) ||
        (inc_on && inc_browse_btn_.contains(x, y)) || use_inc_dir_box_.contains(x, y) ||
        append_hb_box_.contains(x, y) || preallocate_box_.contains(x, y) ||
        default_auto_tmm_box_.contains(x, y) || auto_start_box_.contains(x, y) ||
        clipboard_box_.contains(x, y) || check_updates_box_.contains(x, y) ||
        notify_complete_box_.contains(x, y) || prevent_sleep_box_.contains(x, y) ||
        theme_btn_.contains(x, y) || tray_box_.contains(x, y) || assoc_btn_.contains(x, y) ||
        transport_btn_.contains(x, y) || bind_iface_btn_.contains(x, y) ||
        dht_box_.contains(x, y) || pex_box_.contains(x, y) || lsd_box_.contains(x, y) ||
        upnp_box_.contains(x, y) || sched_enabled_box_.contains(x, y) ||
        (sched_on && sched_days_btn_.contains(x, y)) || watch_browse_btn_.contains(x, y) ||
        (!watch_dir_input_.text.empty() && watch_add_btn_.contains(x, y)) ||
        (selected_watch_.has_value() && watch_remove_btn_.contains(x, y)) ||
        (!draft_.watch_folders.empty() && watch_list_rect_.contains(x, y)) ||
        run_ext_cmd_box_.contains(x, y) || queue_enabled_box_.contains(x, y) ||
        enc_btn_.contains(x, y) || anonymous_mode_box_.contains(x, y) ||
        proxy_enabled_box_.contains(x, y) || proxy_leak_box_.contains(x, y) ||
        ip_filter_enabled_box_.contains(x, y) ||
        (ip_on &&
         (ip_filter_trackers_box_.contains(x, y) || ip_filter_browse_btn_.contains(x, y))) ||
        (!draft_.banned_ips.empty() && clear_banned_btn_.contains(x, y))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool SettingsDialog::OnMouseDown(
    float x, float y, const std::function<std::optional<std::filesystem::path>()>& pick_folder,
    const std::function<std::optional<std::filesystem::path>()>& pick_filter_file,
    const std::function<bool(bool enable)>& set_associations,
    const std::function<void()>& clear_banned_peers) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    hovered_tooltip_.reset();
    tooltip_changed_ = false;

    if (dropdown_.open) {
        const bool on_same_trigger = (dropdown_.id == 1 && theme_btn_.contains(x, y)) ||
                                     (dropdown_.id == 2 && sched_days_btn_.contains(x, y)) ||
                                     (dropdown_.id == 3 && transport_btn_.contains(x, y)) ||
                                     (dropdown_.id == 4 && enc_btn_.contains(x, y)) ||
                                     (dropdown_.id == 5 && bind_iface_btn_.contains(x, y)) ||
                                     (dropdown_.id == 7 && seed_limit_action_btn_.contains(x, y));
        if (on_same_trigger) {
            dropdown_.Close();
            return true;
        }
        if (const auto hit = dropdown_.HitTestItem(x, y)) {
            if (dropdown_.id == 1) {
                draft_.theme_mode = static_cast<ThemeMode>(*hit);
                if (draft_.theme_mode == ThemeMode::Dark)
                    draft_.dark_theme = true;
                else if (draft_.theme_mode == ThemeMode::Light)
                    draft_.dark_theme = false;
            } else if (dropdown_.id == 2) {
                draft_.alt_speed.days = static_cast<ScheduleDays>(*hit);
            } else if (dropdown_.id == 3) {
                draft_.transport_mode = static_cast<TransportMode>(*hit);
            } else if (dropdown_.id == 4) {
                draft_.encryption = static_cast<EncryptionPolicy>(*hit);
            } else if (dropdown_.id == 5 && *hit < iface_names_.size()) {
                draft_.bind_interface = iface_names_[*hit];
            } else if (dropdown_.id == 7) {
                draft_.seed_limit_action =
                    *hit == 1U ? SeedLimitAction::RemoveTorrent : SeedLimitAction::Pause;
            } else if (dropdown_.id == 6) {
                draft_.proxy.type = (*hit == 1) ? ProxyType::Http : ProxyType::Socks5;
            }
            dropdown_.Close();
            return true;
        }
        const bool on_other_trigger =
            theme_btn_.contains(x, y) ||
            (draft_.alt_speed.schedule_enabled && sched_days_btn_.contains(x, y)) ||
            transport_btn_.contains(x, y) || bind_iface_btn_.contains(x, y) ||
            enc_btn_.contains(x, y) || (draft_.proxy.enabled && proxy_type_btn_.contains(x, y));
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

    const auto is_input_enabled = [this](const TextInputState* inp) -> bool {
        if (inp == &inc_dir_input_) {
            return draft_.storage_staging.use_incomplete_dir;
        }
        if (inp == &sched_start_input_ || inp == &sched_end_input_) {
            return draft_.alt_speed.schedule_enabled;
        }
        if (inp == &ext_cmd_input_) {
            return draft_.completion.run_external_command;
        }
        if (inp == &queue_dl_input_ || inp == &queue_ul_input_ || inp == &queue_total_input_) {
            return draft_.queue.enabled;
        }
        if (inp == &proxy_host_input_ || inp == &proxy_port_input_ || inp == &proxy_user_input_) {
            return draft_.proxy.enabled;
        }
        if (inp == &ip_filter_path_input_) {
            return draft_.ip_filter.enabled;
        }
        return true;
    };

    for (const auto& [inp, r] : std::array<std::pair<TextInputState*, SkRect>, 21>{
             {{&save_dir_input_, save_rect_},
              {&inc_dir_input_, inc_dir_rect_},
              {&alt_dl_input_, alt_dl_rect_},
              {&alt_ul_input_, alt_ul_rect_},
              {&sched_start_input_, sched_start_rect_},
              {&sched_end_input_, sched_end_rect_},
              {&watch_dir_input_, watch_dir_rect_},
              {&watch_cat_input_, watch_cat_rect_},
              {&ext_cmd_input_, ext_cmd_rect_},
              {&port_input_, port_rect_},
              {&dl_limit_input_, dl_rect_},
              {&ul_limit_input_, ul_rect_},
              {&proxy_host_input_, proxy_host_rect_},
              {&proxy_port_input_, proxy_port_rect_},
              {&proxy_user_input_, proxy_user_rect_},
              {&ip_filter_path_input_, ip_filter_path_rect_},
              {&queue_dl_input_, queue_dl_rect_},
              {&queue_ul_input_, queue_ul_rect_},
              {&queue_total_input_, queue_total_rect_},
              {&seed_ratio_input_, seed_ratio_rect_},
              {&seed_time_input_, seed_time_rect_}}}) {
        if (r.contains(x, y) && is_input_enabled(inp)) {
            if (!inp->focused) {
                BlurAllInputs();
            }
            if (HandleTextInputMouseDown(*inp, r, input_font_, x, y)) {
                return true;
            }
        }
    }
    if (proxy_pass_rect_.contains(x, y) && draft_.proxy.enabled) {
        BlurAllInputs();
        proxy_pass_input_.Focus();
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
    if (inc_browse_btn_.contains(x, y) && draft_.storage_staging.use_incomplete_dir &&
        pick_folder) {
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
        draft_.watch_folders.push_back(
            WatchFolderConfig{.watch_dir = std::filesystem::path(watch_dir_input_.text),
                              .category = watch_cat_input_.text,
                              .save_path = {}});
        watch_dir_input_.SetText({});
        watch_cat_input_.SetText({});
        return true;
    }
    if (watch_remove_btn_.contains(x, y) && selected_watch_.has_value() &&
        *selected_watch_ < draft_.watch_folders.size()) {
        draft_.watch_folders.erase(draft_.watch_folders.begin() +
                                   static_cast<std::ptrdiff_t>(*selected_watch_));
        selected_watch_.reset();
        return true;
    }
    if (watch_list_rect_.contains(x, y)) {
        if (watch_scroll_.BeginScrollbarDrag(
                ScrollState::ScrollbarTrackRect(
                    UiRect{watch_list_rect_.left(), watch_list_rect_.top(),
                           watch_list_rect_.width(), watch_list_rect_.height()}),
                x, y)) {
            return true;
        }
        const float rel_y = std::max(0.0F, y - watch_list_rect_.top() + watch_scroll_.offset_y);
        const auto idx = static_cast<std::size_t>(rel_y / 22.0F);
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
        draft_.storage_staging.append_incomplete_ext =
            !draft_.storage_staging.append_incomplete_ext;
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
        LayoutDropdownPopup(dropdown_,
                            UiRect{sched_days_btn_.left(), sched_days_btn_.top(),
                                   sched_days_btn_.width(), sched_days_btn_.height()},
                            win_w_, win_h_, 24.0F, sched_days_btn_.width());
        return true;
    }
    if (run_ext_cmd_box_.contains(x, y)) {
        draft_.completion.run_external_command = !draft_.completion.run_external_command;
        return true;
    }
    if (ip_filter_browse_btn_.contains(x, y) && draft_.ip_filter.enabled && pick_filter_file) {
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
        LayoutDropdownPopup(dropdown_,
                            UiRect{transport_btn_.left(), transport_btn_.top(),
                                   transport_btn_.width(), transport_btn_.height()},
                            win_w_, win_h_, 24.0F, transport_btn_.width());
        return true;
    }
    if (bind_iface_btn_.contains(x, y) && !iface_labels_.empty()) {
        BlurAllInputs();
        dropdown_.id = 5;
        dropdown_.selected_index = 0U;
        for (std::size_t i = 0; i < iface_names_.size(); ++i) {
            if (iface_names_[i] == draft_.bind_interface) {
                dropdown_.selected_index = i;
                break;
            }
        }
        dropdown_.options = iface_labels_;
        LayoutDropdownPopup(dropdown_,
                            UiRect{bind_iface_btn_.left(), bind_iface_btn_.top(),
                                   bind_iface_btn_.width(), bind_iface_btn_.height()},
                            win_w_, win_h_, 24.0F, bind_iface_btn_.width());
        return true;
    }
    if (enc_btn_.contains(x, y)) {
        BlurAllInputs();
        dropdown_.id = 4;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.encryption);
        dropdown_.options = {"Disabled", "Prefer", "Require"};
        LayoutDropdownPopup(
            dropdown_, UiRect{enc_btn_.left(), enc_btn_.top(), enc_btn_.width(), enc_btn_.height()},
            win_w_, win_h_, 24.0F, enc_btn_.width());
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
            win_w_, win_h_, 24.0F, theme_btn_.width());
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
    if (default_auto_tmm_box_.contains(x, y)) {
        draft_.default_auto_tmm = !draft_.default_auto_tmm;
        return true;
    }
    if (preallocate_box_.contains(x, y)) {
        draft_.storage_staging.preallocate_files = !draft_.storage_staging.preallocate_files;
        return true;
    }
    if (auto_start_box_.contains(x, y)) {
        auto_start_ = !auto_start_;
        return true;
    }
    if (clipboard_box_.contains(x, y)) {
        draft_.clipboard_magnet_watcher = !draft_.clipboard_magnet_watcher;
        return true;
    }
    if (prevent_sleep_box_.contains(x, y)) {
        draft_.prevent_sleep_while_downloading = !draft_.prevent_sleep_while_downloading;
        return true;
    }
    if (check_updates_box_.contains(x, y)) {
        draft_.check_for_updates_on_startup = !draft_.check_for_updates_on_startup;
        return true;
    }
    if (pause_on_complete_box_.contains(x, y)) {
        draft_.pause_on_complete = !draft_.pause_on_complete;
        return true;
    }
    if (seed_limit_action_btn_.contains(x, y)) {
        BlurAllInputs();
        dropdown_.id = 7;
        dropdown_.selected_index = static_cast<std::size_t>(draft_.seed_limit_action);
        dropdown_.options = {"Pause torrent", "Remove torrent (keep files)"};
        LayoutDropdownPopup(dropdown_,
                            UiRect{seed_limit_action_btn_.left(), seed_limit_action_btn_.top(),
                                   seed_limit_action_btn_.width(), seed_limit_action_btn_.height()},
                            win_w_, win_h_, 24.0F, seed_limit_action_btn_.width());
        return true;
    }
    if (anonymous_mode_box_.contains(x, y)) {
        draft_.anonymous_mode = !draft_.anonymous_mode;
        return true;
    }
    if (proxy_enabled_box_.contains(x, y)) {
        draft_.proxy.enabled = !draft_.proxy.enabled;
        return true;
    }
    if (proxy_type_btn_.contains(x, y) && draft_.proxy.enabled) {
        BlurAllInputs();
        dropdown_.id = 6;
        dropdown_.selected_index = (draft_.proxy.type == ProxyType::Http) ? 1U : 0U;
        dropdown_.options = {"SOCKS5", "HTTP"};
        LayoutDropdownPopup(dropdown_,
                            UiRect{proxy_type_btn_.left(), proxy_type_btn_.top(),
                                   proxy_type_btn_.width(), proxy_type_btn_.height()},
                            win_w_, win_h_, 24.0F, proxy_type_btn_.width());
        return true;
    }
    if (proxy_leak_box_.contains(x, y) && draft_.proxy.enabled) {
        draft_.proxy.strict_leak_guard = !draft_.proxy.strict_leak_guard;
        return true;
    }
    if (ip_filter_enabled_box_.contains(x, y)) {
        draft_.ip_filter.enabled = !draft_.ip_filter.enabled;
        return true;
    }
    if (ip_filter_trackers_box_.contains(x, y) && draft_.ip_filter.enabled) {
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
    BlurAllInputs();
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
    draft_.alt_speed.start_minute =
        ParseHhMmOr(sched_start_input_.text, draft_.alt_speed.start_minute);
    draft_.alt_speed.end_minute = ParseHhMmOr(sched_end_input_.text, draft_.alt_speed.end_minute);
    draft_.completion.command_template = ext_cmd_input_.text;

    draft_.proxy.host = proxy_host_input_.text;
    const std::uint64_t pp = ParseUintOr(proxy_port_input_.text, draft_.proxy.port);
    draft_.proxy.port = static_cast<std::uint16_t>(std::clamp<std::uint64_t>(pp, 1, 65535));
    draft_.proxy.username = proxy_user_input_.text;
    draft_.proxy.password = proxy_pass_input_.text;

    draft_.ip_filter.file_path = std::filesystem::path(ip_filter_path_input_.text);

    draft_.queue.max_active_downloads = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_dl_input_.text, 3), 1, 100));
    draft_.queue.max_active_seeds = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_ul_input_.text, 3), 1, 100));
    draft_.queue.max_active_total = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(ParseUintOr(queue_total_input_.text, 5), 1, 200));
    if (!seed_ratio_input_.text.empty()) {
        double ratio = 0.0;
        const auto [ptr, ec] =
            std::from_chars(seed_ratio_input_.text.data(),
                            seed_ratio_input_.text.data() + seed_ratio_input_.text.size(), ratio);
        if (ec == std::errc() && ratio >= 0.0) {
            draft_.seed_ratio_limit = ratio;
        }
    } else {
        draft_.seed_ratio_limit = 0.0;
    }
    draft_.seed_time_limit_minutes = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(ParseUintOr(seed_time_input_.text, 0), 525600U));

    result_ = draft_;
    Close();
}

bool SettingsDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                               const std::function<std::string()>& get_clipboard,
                               const std::function<void(std::string_view)>& set_clipboard) {
    if (!open_) {
        return false;
    }
    hovered_tooltip_.reset();
    tooltip_changed_ = false;
    if (vk == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        if ((watch_dir_input_.focused || watch_cat_input_.focused) &&
            !watch_dir_input_.text.empty()) {
            draft_.watch_folders.push_back(
                WatchFolderConfig{.watch_dir = std::filesystem::path(watch_dir_input_.text),
                                  .category = watch_cat_input_.text,
                                  .save_path = {}});
            watch_dir_input_.SetText({});
            watch_cat_input_.SetText({});
            return true;
        }
        TrySave();
        return true;
    }
    if (vk == VK_TAB) {
        std::vector<TextInputState*> fields;
        if (active_tab_ == Tab::General) {
            fields.push_back(&save_dir_input_);
            if (draft_.storage_staging.use_incomplete_dir) {
                fields.push_back(&inc_dir_input_);
            }
        } else if (active_tab_ == Tab::Connection) {
            fields = {&port_input_, &dl_limit_input_, &ul_limit_input_};
        } else if (active_tab_ == Tab::Speed) {
            fields = {&alt_dl_input_, &alt_ul_input_};
            if (draft_.alt_speed.schedule_enabled) {
                fields.push_back(&sched_start_input_);
                fields.push_back(&sched_end_input_);
            }
        } else if (active_tab_ == Tab::Automation) {
            fields = {&watch_dir_input_, &watch_cat_input_};
            if (draft_.completion.run_external_command) {
                fields.push_back(&ext_cmd_input_);
            }
        } else if (active_tab_ == Tab::Queue) {
            if (draft_.queue.enabled) {
                fields.push_back(&queue_dl_input_);
                fields.push_back(&queue_ul_input_);
                fields.push_back(&queue_total_input_);
            }
            fields.push_back(&seed_ratio_input_);
            fields.push_back(&seed_time_input_);
        } else if (active_tab_ == Tab::Privacy) {
            if (draft_.proxy.enabled) {
                fields.push_back(&proxy_host_input_);
                fields.push_back(&proxy_port_input_);
                fields.push_back(&proxy_user_input_);
                fields.push_back(&proxy_pass_input_);
            }
            if (draft_.ip_filter.enabled) {
                fields.push_back(&ip_filter_path_input_);
            }
        }
        CycleTextInputFocus(fields, shift);
        return true;
    }
    TextInputState* active = FocusedInput();
    if (active == nullptr) {
        return true;
    }
    (void)HandleTextInputKey(*active, vk, ctrl, shift,
                             TextInputKeyCallbacks{get_clipboard, set_clipboard});
    return true;
}

bool SettingsDialog::OnMouseWheel(float delta_y) {
    if (!open_) {
        return false;
    }
    if (active_tab_ == Tab::Automation && watch_list_rect_.contains(mouse_x_, mouse_y_)) {
        watch_scroll_.ScrollBy(-delta_y * 36.0F);
        return true;
    }
    return false;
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

TextInputState* SettingsDialog::FocusedInput() noexcept {
    const std::array<TextInputState*, 22> all{
        &save_dir_input_,       &inc_dir_input_,    &port_input_,       &dl_limit_input_,
        &ul_limit_input_,       &alt_dl_input_,     &alt_ul_input_,     &sched_start_input_,
        &sched_end_input_,      &watch_dir_input_,  &watch_cat_input_,  &ext_cmd_input_,
        &proxy_host_input_,     &proxy_port_input_, &proxy_user_input_, &proxy_pass_input_,
        &ip_filter_path_input_, &queue_dl_input_,   &queue_ul_input_,   &queue_total_input_,
        &seed_ratio_input_,     &seed_time_input_};
    for (TextInputState* input : all) {
        if (input->focused) {
            return input;
        }
    }
    return nullptr;
}

} // namespace harbour
