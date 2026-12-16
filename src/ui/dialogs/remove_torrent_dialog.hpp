#pragma once

#include "storage/disk_manager.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/theme.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace harbour {

struct RemoveTorrentDecision {
    std::vector<TorrentId> ids;
    bool delete_files{false};
};

class RemoveTorrentDialog {
public:
    void Open(std::vector<TorrentId> ids, std::string summary_name, bool default_delete_files);
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y);
    bool OnKeyDown(std::uint32_t vk);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<RemoveTorrentDecision> TakeDecision();

private:
    void Confirm();

    bool open_{false};
    int focus_idx_{1};
    std::vector<TorrentId> ids_;
    std::string prompt_text_;
    bool delete_files_{false};
    std::optional<RemoveTorrentDecision> decision_;

    SkRect checkbox_rect_{};
    SkRect cancel_btn_{};
    SkRect remove_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    AnimatedFloat check_anim_{};
};

} // namespace harbour
