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
#include "ui/layout/animation.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

namespace harbour {

struct TorrentOptionsSubmission {
    TorrentId torrent_id{0};
    bool is_batch{false};
    std::vector<TorrentId> batch_ids;
    std::optional<std::uint64_t> batch_download_limit_bps;
    std::optional<std::uint64_t> batch_upload_limit_bps;
    std::optional<double> batch_seed_ratio_override;
    std::optional<std::int32_t> batch_seed_time_override_minutes;
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    double seed_ratio_override{-1.0};
    std::int32_t seed_time_override_minutes{-1};
    std::vector<std::vector<std::string>> trackers;
    std::vector<std::string> web_seeds;
    std::optional<Endpoint> manual_peer;
    bool sequential{false};
    bool first_last_piece_priority{false};
    bool super_seeding{false};
    std::optional<CompletionModeOverride> completion_mode_override;
};

class TorrentOptionsDialog {
public:
    enum class Tab : std::size_t { Limits = 0, Trackers = 1, WebSeeds = 2 };

    void Open(const TorrentSnapshot& snap, Tab initial_tab = Tab::Limits);
    void OpenBatch(std::span<const TorrentSnapshot* const> snaps);
    void Close() noexcept { open_ = false; }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    void OnMouseUp() noexcept {
        list_scroll_.EndScrollbarDrag();
        for (TextInputState* inp : std::array<TextInputState*, 7>{
                 &dl_input_, &ul_input_, &ratio_ovr_input_, &time_ovr_input_, &peer_input_,
                 &tracker_input_, &webseed_input_}) {
            inp->mouse_selecting = false;
        }
    }
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                   const std::function<std::string()>& get_clipboard,
                   const std::function<void(std::string_view)>& set_clipboard = {});
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<TorrentOptionsSubmission> TakeSubmission();

private:
    void BlurAll() noexcept;
    void TrySave(bool close_after);
    TextInputState* FocusedInput() noexcept;

    bool open_{false};
    bool is_batch_{false};
    TorrentId torrent_id_{0};
    std::vector<TorrentId> batch_ids_;
    Tab active_tab_{Tab::Limits};

    TextInputState dl_input_;
    TextInputState ul_input_;
    TextInputState ratio_ovr_input_;
    TextInputState time_ovr_input_;
    TextInputState peer_input_;
    TextInputState tracker_input_;
    TextInputState webseed_input_;
    SkFont input_font_{};

    std::vector<std::string> trackers_;
    std::vector<std::string> web_seeds_;
    std::optional<std::size_t> selected_tracker_;
    std::optional<std::size_t> selected_webseed_;
    ScrollState list_scroll_;
    std::string error_text_;
    std::optional<TorrentOptionsSubmission> submission_;

    SkRect tab_bar_rect_{};
    std::array<SkRect, 3> tab_rects_{};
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

    bool sequential_{false};
    bool first_last_piece_priority_{false};
    bool super_seeding_{false};

    SkRect seq_box_{};
    SkRect first_last_box_{};
    SkRect super_seed_box_{};
    SkRect after_download_btn_{};
    CompletionModeOverride initial_completion_mode_{CompletionModeOverride::Global};
    CompletionModeOverride completion_mode_{CompletionModeOverride::Global};
    DropdownState completion_dropdown_;
    float win_w_{0.0F};
    float win_h_{0.0F};

    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    std::optional<std::size_t> hovered_tab_;
};

} // namespace harbour
