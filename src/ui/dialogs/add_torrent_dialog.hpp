#pragma once

#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/torrent_meta.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/file_tree.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace harbour {

struct AddTorrentSubmission {
    bool is_magnet{false};
    std::filesystem::path torrent_path;
    std::string magnet_uri;
    std::optional<TorrentMeta> resolved_meta;
    std::filesystem::path save_dir;
    std::string category;
    bool auto_tmm{true};
    bool start_paused{false};
    CompletionModeOverride completion_mode{CompletionModeOverride::Global};
    std::vector<FilePriority> priorities;
};

class AddTorrentDialog {
public:
    enum class Mode { Hidden, TorrentFile, MagnetUri };

    void OpenTorrent(std::filesystem::path torrent_path, TorrentMeta meta,
                     std::filesystem::path default_save_dir,
                     std::vector<CategoryConfig> categories = {}, bool default_auto_tmm = true,
                     std::string last_save_dir = {});
    void OpenMagnet(std::filesystem::path default_save_dir, std::string initial_text = {},
                    std::vector<CategoryConfig> categories = {}, bool default_auto_tmm = true,
                    std::string last_save_dir = {});
    void ApplyMetadataPreview(TorrentMeta meta);
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return mode_ != Mode::Hidden; }
    [[nodiscard]] bool HasResolvedMetadata() const noexcept { return !meta_.files.empty(); }
    [[nodiscard]] std::string MagnetInfoHashHex() const;
    [[nodiscard]] std::string_view MagnetUriText() const noexcept { return magnet_input_.text; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y,
                     const std::function<std::optional<std::filesystem::path>()>& pick_folder);
    void OnMouseUp() noexcept {
        file_scroll_.EndScrollbarDrag();
        magnet_input_.mouse_selecting = false;
        save_dir_input_.mouse_selecting = false;
    }
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                   const std::function<std::string()>& get_clipboard,
                   const std::function<void(std::string_view)>& set_clipboard = {});
    bool OnChar(std::uint32_t codepoint);
    bool StepAnimation(float dt_sec, bool animations_enabled) noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

    [[nodiscard]] std::optional<AddTorrentSubmission> TakeSubmission();

private:
    void TrySubmit();
    void RebuildFileTree();
    void RefreshDiskSpace() noexcept;

    Mode mode_{Mode::Hidden};
    std::filesystem::path torrent_path_;
    TorrentMeta meta_;
    std::vector<bool> selected_files_;
    std::vector<AnimatedFloat> file_anims_;
    FileTreeModel file_tree_;
    std::vector<CategoryConfig> categories_;
    std::size_t selected_category_idx_{0};
    std::filesystem::path default_save_dir_;
    std::string manual_save_dir_;
    TextInputState save_dir_input_;
    TextInputState magnet_input_;
    ScrollState file_scroll_;
    SkFont input_font_{};
    std::string error_text_;
    std::optional<AddTorrentSubmission> submission_;

    SkRect browse_btn_{};
    SkRect category_btn_{};
    SkRect auto_tmm_box_{};
    SkRect start_paused_box_{};
    SkRect after_download_btn_{};
    bool start_paused_{false};
    CompletionModeOverride completion_mode_{CompletionModeOverride::Global};
    bool auto_tmm_{true};
    AnimatedFloat auto_tmm_anim_{};
    SkRect select_all_btn_{};
    SkRect select_none_btn_{};
    SkRect ok_btn_{};
    SkRect cancel_btn_{};
    SkRect save_rect_{};
    SkRect magnet_rect_{};
    SkRect file_list_rect_{};
    float mouse_x_{0.0F};
    float mouse_y_{0.0F};
    float win_w_{760.0F};
    float win_h_{440.0F};
    DropdownState dropdown_;
    std::string cached_disk_space_path_;
    std::optional<std::uint64_t> cached_free_bytes_;
};

} // namespace harbour
