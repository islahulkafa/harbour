#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"
#include "platform/endpoint.hpp"
#include "session/snapshot.hpp"
#include "storage/disk_manager.hpp"
#include "ui/animation.hpp"
#include "ui/theme.hpp"
#include "ui/widget_state.hpp"
#include "ui/win32_window.hpp"

namespace harbour {

struct TorrentOptionsSubmission {
    TorrentId torrent_id{0};
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    double seed_ratio_override{-1.0};
    std::int32_t seed_time_override_minutes{-1};
    std::vector<std::vector<std::string>> trackers;
    std::vector<std::string> web_seeds;
    std::optional<Endpoint> manual_peer;
};

class TorrentOptionsDialog {
public:
    void Open(const TorrentSnapshot& snap);
    void Close() noexcept { open_ = false; }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(
        SkCanvas* canvas,
        float win_w,
        float win_h,
        const SkFont& body_font,
        const ThemePalette& palette,
        bool cursor_visible
    );

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(
        std::uint32_t vk,
        bool ctrl,
        bool shift,
        const std::function<std::string()>& get_clipboard
    );
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<TorrentOptionsSubmission> TakeSubmission();

private:
    enum class Tab : std::size_t {
        Limits = 0,
        Trackers = 1,
        WebSeeds = 2
    };

    void BlurAll() noexcept;
    void TrySave(bool close_after);
    TextInputState* FocusedInput() noexcept;

    bool open_{false};
    TorrentId torrent_id_{0};
    Tab active_tab_{Tab::Limits};

    TextInputState dl_input_;
    TextInputState ul_input_;
    TextInputState ratio_ovr_input_;
    TextInputState time_ovr_input_;
    TextInputState peer_input_;
    TextInputState tracker_input_;
    TextInputState webseed_input_;

    std::vector<std::string> trackers_;
    std::vector<std::string> web_seeds_;
    std::optional<std::size_t> selected_tracker_;
    std::optional<std::size_t> selected_webseed_;
    ScrollState list_scroll_;
    std::string error_text_;
    std::optional<TorrentOptionsSubmission> submission_;

    SkRect tab_bar_rect_{};
    SkRect dl_rect_{};
    SkRect ul_rect_{};
    SkRect ratio_ovr_rect_{};
    SkRect time_ovr_rect_{};
    SkRect peer_rect_{};
    SkRect add_peer_btn_{};
    SkRect tracker_rect_{};
    SkRect add_tracker_btn_{};
    SkRect remove_tracker_btn_{};
    SkRect webseed_rect_{};
    SkRect add_webseed_btn_{};
    SkRect remove_webseed_btn_{};
    SkRect list_rect_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};

    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    std::optional<std::size_t> hovered_tab_;
    AnimatedFloat tab_indicator_anim_{0.0F, AnimTiming::kGlideLambda};
    std::array<AnimatedFloat, 3> tab_hover_anims_{};
};

} // namespace harbour
