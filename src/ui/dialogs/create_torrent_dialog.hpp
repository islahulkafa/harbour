#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"
#include "torrent/torrent_meta.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

namespace harbour {

struct CreateTorrentSubmission {
    std::vector<std::byte> torrent_bytes;
    std::filesystem::path output_torrent_path;
    std::filesystem::path source_save_dir;
    bool start_seeding{true};
};

class CreateTorrentDialog {
public:
    ~CreateTorrentDialog();

    void Open(const std::filesystem::path& prefill_source = {});
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return open_.load(); }
    [[nodiscard]] bool IsBuilding() const noexcept { return building_.load(); }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y,
                     const std::function<std::optional<std::filesystem::path>()>& pick_file,
                     const std::function<std::optional<std::filesystem::path>()>& pick_folder,
                     const std::function<std::optional<std::filesystem::path>(const std::wstring&)>&
                         pick_save_torrent);
    void OnMouseUp() noexcept {
        source_input_.mouse_selecting = false;
        trackers_input_.mouse_selecting = false;
        webseeds_input_.mouse_selecting = false;
        comment_input_.mouse_selecting = false;
    }
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                   const std::function<std::string()>& get_clipboard,
                   const std::function<void(std::string_view)>& set_clipboard = {});
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<CreateTorrentSubmission> TakeSubmission();
    void SetProgressWakeCallback(std::function<void()> cb);

private:
    void StartBuild(std::filesystem::path out_path);
    void CancelBuild() noexcept;
    void BlurAll() noexcept;
    TextInputState* FocusedInput() noexcept;

    std::atomic<bool> open_{false};
    TextInputState source_input_;
    TextInputState trackers_input_;
    TextInputState webseeds_input_;
    TextInputState comment_input_;
    std::size_t piece_size_idx_{0};
    TorrentVersion version_{TorrentVersion::Hybrid};
    bool is_private_{false};
    bool start_seeding_{true};
    AnimatedFloat private_anim_{};
    AnimatedFloat seed_anim_{1.0F};

    std::atomic<bool> building_{false};
    std::atomic<float> progress_{0.0F};
    std::mutex result_mutex_;
    std::string error_text_;
    std::optional<CreateTorrentSubmission> submission_;
    std::function<void()> wake_cb_;
    std::jthread worker_;
    SkFont input_font_{};

    SkRect source_rect_{};
    SkRect file_btn_{};
    SkRect folder_btn_{};
    SkRect piece_btn_{};
    SkRect format_btn_{};
    float win_w_{520.0F};
    float win_h_{440.0F};
    DropdownState dropdown_;
    SkRect trackers_rect_{};
    SkRect webseeds_rect_{};
    SkRect comment_rect_{};
    SkRect private_box_{};
    SkRect seed_box_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
};

} // namespace harbour
