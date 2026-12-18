#pragma once

#include "session/settings.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"

#include <chrono>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace harbour {

struct DialogFonts;

class SettingsDialog {
public:
    static constexpr float kRailW = 84.0F;
    static constexpr float kRailRowH = 56.0F;

    void Open(const SessionSettings& current, bool associations_registered = false,
              std::size_t ip_filter_rules = 0, bool auto_start = false);
    [[nodiscard]] bool AutoStartEnabled() const noexcept { return auto_start_; }
    void SelectTab(int index) noexcept {
        if (index >= 0 && index < 6) {
            active_tab_ = static_cast<Tab>(index);
        }
    }
    void Close() noexcept {
        open_ = false;
        dropdown_.Close();
        hovered_tooltip_.reset();
    }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }
    [[nodiscard]] ThemeMode DraftThemeMode() const noexcept { return draft_.theme_mode; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible);

    bool OnMouseMove(float x, float y);
    void OnMouseUp() noexcept {
        watch_scroll_.EndScrollbarDrag();
        for (TextInputState* inp : std::array<TextInputState*, 22>{
                 &save_dir_input_,   &inc_dir_input_,        &port_input_,
                 &dl_limit_input_,   &ul_limit_input_,       &alt_dl_input_,
                 &alt_ul_input_,     &sched_start_input_,    &sched_end_input_,
                 &watch_dir_input_,  &watch_cat_input_,      &ext_cmd_input_,
                 &proxy_host_input_, &proxy_port_input_,     &proxy_user_input_,
                 &proxy_pass_input_, &ip_filter_path_input_, &queue_dl_input_,
                 &queue_ul_input_,   &queue_total_input_,    &seed_ratio_input_,
                 &seed_time_input_}) {
            if (inp != nullptr) {
                inp->mouse_selecting = false;
            }
        }
    }
    bool OnMouseWheel(float delta_y);
    bool
    OnMouseDown(float x, float y,
                const std::function<std::optional<std::filesystem::path>()>& pick_folder,
                const std::function<std::optional<std::filesystem::path>()>& pick_filter_file = {},
                const std::function<bool(bool enable)>& set_associations = {},
                const std::function<void()>& clear_banned_peers = {});
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                   const std::function<std::string()>& get_clipboard,
                   const std::function<void(std::string_view)>& set_clipboard = {});
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;
    [[nodiscard]] bool HasPendingTooltip() const noexcept { return hovered_tooltip_.has_value(); }
    [[nodiscard]] bool ConsumeTooltipChanged() noexcept {
        const bool ch = tooltip_changed_;
        tooltip_changed_ = false;
        return ch;
    }

    [[nodiscard]] std::optional<SessionSettings> TakeSavedSettings();

private:
    enum class Tab : std::size_t {
        General = 0,
        Connection = 1,
        Speed = 2,
        Automation = 3,
        Queue = 4,
        Privacy = 5
    };

    void DrawActiveTab(SkCanvas* canvas, SkRect panel_box, SkRect content, const DialogFonts& fonts,
                       const ThemePalette& palette, bool cursor_visible);
    void BlurAllInputs() noexcept;
    void TrySave();
    TextInputState* FocusedInput() noexcept;

    bool open_{false};
    bool associations_registered_{false};
    std::size_t ip_filter_rules_{0};
    Tab active_tab_{Tab::General};
    SessionSettings draft_{};

    TextInputState save_dir_input_;
    TextInputState inc_dir_input_;
    TextInputState port_input_;
    TextInputState dl_limit_input_;
    TextInputState ul_limit_input_;
    TextInputState alt_dl_input_;
    TextInputState alt_ul_input_;
    TextInputState sched_start_input_;
    TextInputState sched_end_input_;
    TextInputState watch_dir_input_;
    TextInputState watch_cat_input_;
    TextInputState ext_cmd_input_;
    TextInputState proxy_host_input_;
    TextInputState proxy_port_input_;
    TextInputState proxy_user_input_;
    TextInputState proxy_pass_input_;
    TextInputState ip_filter_path_input_;
    TextInputState queue_dl_input_;
    TextInputState queue_ul_input_;
    TextInputState queue_total_input_;
    TextInputState seed_ratio_input_;
    TextInputState seed_time_input_;
    std::optional<SessionSettings> result_;
    std::vector<std::string> iface_names_;
    std::vector<std::string> iface_labels_;

    SkRect tab_bar_rect_{};
    SkRect save_rect_{};
    SkRect browse_btn_{};
    SkRect use_inc_dir_box_{};
    SkRect inc_dir_rect_{};
    SkRect inc_browse_btn_{};
    SkRect append_hb_box_{};
    SkRect preallocate_box_{};
    SkRect default_auto_tmm_box_{};
    SkRect notify_complete_box_{};
    SkRect prevent_sleep_box_{};
    SkRect auto_start_box_{};
    SkRect clipboard_box_{};
    SkRect check_updates_box_{};
    bool auto_start_{false};
    AnimatedFloat auto_start_anim_{};
    AnimatedFloat clipboard_anim_{};
    AnimatedFloat check_updates_anim_{};
    SkRect port_rect_{};
    SkRect dl_rect_{};
    SkRect ul_rect_{};
    SkRect transport_btn_{};
    SkRect bind_iface_btn_{};
    SkRect enc_btn_{};
    SkRect theme_btn_{};
    SkRect dht_box_{};
    SkRect pex_box_{};
    SkRect lsd_box_{};
    SkRect upnp_box_{};
    SkRect tray_box_{};
    SkRect assoc_btn_{};

    SkRect proxy_enabled_box_{};
    SkRect proxy_leak_box_{};
    SkRect proxy_type_btn_{};
    SkRect anonymous_mode_box_{};
    SkRect proxy_host_rect_{};
    SkRect proxy_port_rect_{};
    SkRect proxy_user_rect_{};
    SkRect proxy_pass_rect_{};
    SkRect ip_filter_enabled_box_{};
    SkRect ip_filter_trackers_box_{};
    SkRect ip_filter_path_rect_{};
    SkRect ip_filter_browse_btn_{};
    SkRect clear_banned_btn_{};
    SkRect queue_enabled_box_{};
    SkRect queue_dl_rect_{};
    SkRect queue_ul_rect_{};
    SkRect queue_total_rect_{};
    SkRect seed_ratio_rect_{};
    SkRect seed_time_rect_{};
    SkRect alt_dl_rect_{};
    SkRect alt_ul_rect_{};
    SkRect sched_enabled_box_{};
    SkRect sched_start_rect_{};
    SkRect sched_end_rect_{};
    SkRect sched_days_btn_{};
    SkRect watch_dir_rect_{};
    SkRect watch_browse_btn_{};
    SkRect watch_cat_rect_{};
    SkRect watch_add_btn_{};
    SkRect watch_remove_btn_{};
    SkRect watch_list_rect_{};
    ScrollState watch_scroll_;
    SkRect run_ext_cmd_box_{};
    SkRect ext_cmd_rect_{};
    std::optional<std::size_t> selected_watch_;

    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    float win_w_{620.0F};
    float win_h_{548.0F};
    std::optional<std::size_t> hovered_tab_;
    DropdownState dropdown_;
    SkFont input_font_{};
    std::vector<TooltipZone> tooltip_zones_;
    std::optional<TooltipZone> hovered_tooltip_;
    bool tooltip_changed_{false};
    std::chrono::steady_clock::time_point tooltip_hover_since_{};

    AnimatedFloat tab_indicator_anim_{0.0F, AnimTiming::kGlideLambda};
    std::array<AnimatedFloat, 6> tab_hover_anims_{};
    AnimatedFloat queue_enabled_anim_{};
    AnimatedFloat use_inc_dir_anim_{};
    AnimatedFloat append_hb_anim_{};
    AnimatedFloat preallocate_anim_{};
    AnimatedFloat default_auto_tmm_anim_{};
    AnimatedFloat notify_complete_anim_{};
    AnimatedFloat prevent_sleep_anim_{};
    AnimatedFloat sched_enabled_anim_{};
    AnimatedFloat run_ext_cmd_anim_{};
    AnimatedFloat dht_anim_{};
    AnimatedFloat pex_anim_{};
    AnimatedFloat lsd_anim_{};
    AnimatedFloat upnp_anim_{};
    AnimatedFloat tray_anim_{};
    AnimatedFloat proxy_enabled_anim_{};
    AnimatedFloat proxy_leak_anim_{};
    AnimatedFloat anonymous_mode_anim_{};
    AnimatedFloat ip_filter_enabled_anim_{};
    AnimatedFloat ip_filter_trackers_anim_{};
};

} // namespace harbour
