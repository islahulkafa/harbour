#pragma once

#include "session/session.hpp"
#include "session/snapshot.hpp"
#include "ui/add_torrent_dialog.hpp"
#include "ui/animation.hpp"
#include "ui/d3d12_skia_backend.hpp"
#include "ui/icons.hpp"
#include "ui/remove_torrent_dialog.hpp"
#include "ui/settings_dialog.hpp"
#include "ui/speed_chart.hpp"
#include "ui/theme.hpp"
#include "ui/ui_state.hpp"
#include "ui/widgets.hpp"
#include "ui/widget_state.hpp"
#include "ui/win32_window.hpp"
#include "ui/yoga_node.hpp"

#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace harbour {

class HarbourApp {
public:
    HarbourApp() = default;
    ~HarbourApp() noexcept;

    HarbourApp(const HarbourApp&) = delete;
    HarbourApp& operator=(const HarbourApp&) = delete;

    bool Initialize(const std::vector<std::string>& initial_args = {});
    int Run();
    void Shutdown() noexcept;

private:
    enum class SidebarFilter {
        All = 0,
        Downloading,
        Seeding,
        Completed,
        Paused,
        Active,
        Error
    };

    enum class InspectorTab { General = 0, Trackers, Peers, Files };

    struct ToolbarButtonDef {
        IconId icon{IconId::FilePlus};
        std::string tooltip;
        std::uint8_t group{0};
        SkRect rect{};
        bool primary{false};
        bool enabled{true};
    };

    struct SecondaryHost {
        Win32Window window;
        D3D12SkiaBackend backend;
        bool active{false};
    };

    void InitFonts();
    void RebuildLayout();
    void OnWakeFromSession();
    void OnCursorTick();
    void ResetCursorBlink() noexcept;
    void UpdateAnimationTargets();
    bool StepAnimations(float dt_sec) noexcept;
    void RenderFrame();

    void DrawToolbar(SkCanvas* canvas, SkRect area);
    void DrawSidebar(SkCanvas* canvas, SkRect area, const std::vector<TorrentSnapshot>& all);
    void DrawTorrentTable(SkCanvas* canvas, SkRect area, std::vector<const TorrentSnapshot*> rows);
    void DrawInspector(SkCanvas* canvas, SkRect area, const TorrentSnapshot* selected);

    void OnMouseMove(float phys_x, float phys_y);
    void OnMouseButton(
        MouseButton btn,
        bool down,
        float phys_x,
        float phys_y,
        bool ctrl,
        bool shift
    );
    void OnMouseWheel(float delta_y, float phys_x, float phys_y, bool ctrl);
    void OnKey(std::uint32_t vk, bool down, bool ctrl, bool shift, bool alt);
    void OnChar(std::uint32_t codepoint);
    void OnDropFiles(std::vector<std::filesystem::path> paths);
    void OnTrayCommand(std::uint32_t command_id);

    void OpenTorrentFromPath(const std::filesystem::path& path);
    void OpenMagnetWindow(std::string initial_text = {});
    void OpenSettingsWindow();
    void OpenRemoveWindow(bool default_delete_files);
    bool EnsureSecondaryHost(
        SecondaryHost& host,
        const std::wstring& title,
        int width,
        int height,
        Win32Callbacks callbacks,
        bool resizable
    );
    void CloseSecondaryHost(SecondaryHost& host) noexcept;
    void RenderAddWindow();
    void RenderSettingsWindow();
    void RenderRemoveWindow();
    void OpenHeaderColumnMenu(float x, float y);
    void OpenRowContextMenu(float x, float y);
    void ScrollTableRowIntoView(std::size_t row_idx) noexcept;
    void SaveUiStateNow() const noexcept;
    void ApplyTheme(bool dark);
    void PauseSelected();
    void ResumeSelected();
    void RemoveSelected(bool delete_files);
    void ExecuteContextAction(int action);
    [[nodiscard]] std::vector<const TorrentSnapshot*> FilteredAndSortedRows(
        const SessionSnapshot& snap
    ) const;
    [[nodiscard]] const TorrentSnapshot* PrimarySelectedTorrent(
        const SessionSnapshot& snap
    ) const;
    bool ApplyPendingDialogSubmissions();

    Win32Window window_;
    D3D12SkiaBackend backend_;
    std::unique_ptr<Session> session_;
    std::shared_ptr<const SessionSnapshot> snapshot_;
    std::unordered_map<TorrentId, TorrentState> prev_states_;

    ThemePalette palette_{ThemePalette::Dark()};
    bool dark_theme_{true};
    bool pre_settings_dark_theme_{true};

    SkFont font_body_;
    SkFont font_small_;
    SkFont font_header_;
    SkFont font_title_;

    YogaNode layout_root_;
    SkRect toolbar_rect_{};
    SkRect sidebar_rect_{};
    SkRect table_rect_{};
    SkRect split_rect_{};
    SkRect inspector_rect_{};

    std::vector<ToolbarButtonDef> toolbar_buttons_;
    std::optional<std::size_t> hovered_toolbar_idx_;
    std::chrono::steady_clock::time_point toolbar_hover_since_{};
    TextInputState search_input_;
    SkRect search_rect_{};
    std::vector<SkRect> sidebar_item_rects_;
    SidebarFilter active_filter_{SidebarFilter::All};

    ScrollState table_scroll_;
    std::vector<float> col_widths_{240.0F, 84.0F, 132.0F, 96.0F, 88.0F, 88.0F, 72.0F, 72.0F, 56.0F};
    std::array<float, 9> custom_col_widths_{};
    std::array<bool, 9> visible_cols_{true, true, true, true, true, true, true, true, true};
    std::optional<std::size_t> resizing_col_;
    float resize_start_x_{0.0F};
    float resize_start_width_{0.0F};
    std::optional<std::chrono::steady_clock::time_point> last_divider_click_time_;
    std::optional<std::size_t> last_divider_click_col_;
    std::size_t sort_column_{0};
    bool sort_ascending_{true};
    std::unordered_set<TorrentId> selected_ids_;
    std::optional<TorrentId> last_anchor_id_;
    std::optional<std::chrono::steady_clock::time_point> last_click_time_;
    TorrentId last_click_id_{0};

    SplitPaneState split_;
    InspectorTab inspector_tab_{InspectorTab::General};
    SkRect inspector_tab_bar_rect_{};
    SkRect inspector_seq_checkbox_rect_{};
    ScrollState inspector_scroll_;
    std::vector<SkRect> file_checkbox_rects_;
    std::vector<SkRect> file_priority_rects_;

    std::unordered_map<TorrentId, SpeedChart> torrent_charts_;
    SpeedChart empty_chart_;
    std::chrono::steady_clock::time_point last_chart_sample_{};
    bool cursor_visible_{true};
    bool animations_enabled_{true};
    std::chrono::steady_clock::time_point last_anim_time_{};
    AnimatedFloat tab_indicator_x_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F, false};
    std::array<AnimatedFloat, 4> tab_hover_anim_{};
    AnimatedFloat sidebar_pill_y_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F, false};
    std::array<AnimatedFloat, 7> sidebar_hover_anim_{};
    std::array<AnimatedFloat, 6> toolbar_hover_anim_{};
    AnimatedFloat tooltip_fade_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat context_menu_reveal_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat seq_checkbox_anim_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    std::vector<AnimatedFloat> file_check_anims_;
    std::optional<TorrentId> file_anim_torrent_id_;

    bool context_menu_open_{false};
    SkRect context_menu_rect_{};
    std::vector<ContextMenuItem> context_menu_items_;

    AddTorrentDialog add_dialog_;
    SettingsDialog settings_dialog_;
    RemoveTorrentDialog remove_dialog_;
    SecondaryHost add_host_;
    SecondaryHost settings_host_;
    SecondaryHost remove_host_;
    std::filesystem::path ui_state_path_;

    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    bool allow_background_quit_{false};
    bool shutdown_done_{false};
};

} // namespace harbour
