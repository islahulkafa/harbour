#pragma once

#include "session/settings.hpp"
#include "ui/animation.hpp"
#include "ui/theme.hpp"
#include "ui/widget_state.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace harbour {

class SettingsDialog {
public:
    void Open(const SessionSettings& current);
    void Close() noexcept { open_ = false; }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }
    [[nodiscard]] bool DraftDarkTheme() const noexcept { return draft_.dark_theme; }

    void Draw(
        SkCanvas* canvas,
        float win_w,
        float win_h,
        const SkFont& body_font,
        const ThemePalette& palette,
        bool cursor_visible
    );

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(
        float x,
        float y,
        const std::function<std::optional<std::filesystem::path>()>& pick_folder
    );
    bool OnKeyDown(
        std::uint32_t vk,
        bool ctrl,
        bool shift,
        const std::function<std::string()>& get_clipboard
    );
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;

    [[nodiscard]] std::optional<SessionSettings> TakeSavedSettings();

private:
    void TrySave();
    TextInputState* FocusedInput() noexcept;

    bool open_{false};
    SessionSettings draft_{};
    TextInputState save_dir_input_;
    TextInputState port_input_;
    TextInputState dl_limit_input_;
    TextInputState ul_limit_input_;
    std::optional<SessionSettings> result_;

    SkRect save_rect_{};
    SkRect browse_btn_{};
    SkRect port_rect_{};
    SkRect dl_rect_{};
    SkRect ul_rect_{};
    SkRect enc_btn_{};
    SkRect dht_box_{};
    SkRect pex_box_{};
    SkRect lsd_box_{};
    SkRect upnp_box_{};
    SkRect theme_box_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    AnimatedFloat dht_anim_{};
    AnimatedFloat pex_anim_{};
    AnimatedFloat lsd_anim_{};
    AnimatedFloat upnp_anim_{};
    AnimatedFloat theme_anim_{};
};

} // namespace harbour
