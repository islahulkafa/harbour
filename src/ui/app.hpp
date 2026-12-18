#pragma once

#include "session/session.hpp"
#include "session/snapshot.hpp"
#include "ui/dialogs/about_dialog.hpp"
#include "ui/dialogs/add_torrent_dialog.hpp"
#include "ui/dialogs/create_torrent_dialog.hpp"
#include "ui/dialogs/label_dialog.hpp"
#include "ui/dialogs/remove_torrent_dialog.hpp"
#include "ui/dialogs/rss_dialog.hpp"
#include "ui/dialogs/search_dialog.hpp"
#include "ui/dialogs/settings_dialog.hpp"
#include "ui/dialogs/statistics_dialog.hpp"
#include "ui/dialogs/torrent_options_dialog.hpp"
#include "ui/dialogs/update_dialog.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/desktop_helpers.hpp"
#include "ui/layout/file_tree.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/layout/yoga_node.hpp"
#include "ui/platform/d3d12_skia_backend.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/platform/windows_integration.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/speed_chart.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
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

    static StartupLaunchConfig LaunchConfig(std::span<const std::string> args);
    bool Initialize(const StartupLaunchConfig& launch);
    int Run();
    void Shutdown() noexcept;

private:
    enum class SidebarFilter {
        All = 0,
        Downloading,
        Seeding,
        Completed,
        Resumed,
        Paused,
        Active,
        Inactive,
        Stalled,
        Checking,
        Errored,
        Uncategorized,
        Category,
        Untagged,
        Tag,
        Trackerless,
        TrackerError,
        TrackerHost
    };

    enum class InspectorTab { General = 0, Trackers, Peers, HttpSources, Content, Log, Speed };

    struct ToolbarButtonDef {
        IconId icon{IconId::FilePlus};
        std::string tooltip;
        std::uint8_t group{0};
        SkRect rect{};
        bool primary{false};
        bool enabled{true};
        ColorRgba icon_color{};
    };

    struct SecondaryHost {
        Win32Window window;
        D3D12SkiaBackend backend;
        bool active{false};
        std::chrono::steady_clock::time_point last_anim_time{};
    };

    void InitFonts();
    void RebuildLayout();
    void OnWakeFromSession();
    void OnCursorTick();
    void ResetCursorBlink() noexcept;
    void UpdateAnimationTargets();
    bool StepAnimations(float dt_sec) noexcept;
    void RenderFrame();

    void DrawMenuBar(SkCanvas* canvas, SkRect area);
    void DrawToolbar(SkCanvas* canvas, SkRect area);
    void DrawSidebar(SkCanvas* canvas, SkRect area, const std::vector<TorrentSnapshot>& all);
    void DrawTorrentTable(SkCanvas* canvas, SkRect area, std::vector<const TorrentSnapshot*> rows);
    void DrawInspector(SkCanvas* canvas, SkRect area, const TorrentSnapshot* selected);
    void DrawLogInspector(SkCanvas* canvas, SkRect body);
    void DrawInspectorTabStrip(SkCanvas* canvas, SkRect area);
    [[nodiscard]] std::vector<const LogEntry*> FilteredLogEntries() const;
    void DrawStatusBar(SkCanvas* canvas, SkRect area, const SessionSnapshot& snap,
                       std::size_t visible_count);
    void OpenMenuDropdown(std::size_t menu_idx);

    void OnMouseMove(float phys_x, float phys_y);
    void OnMouseButton(MouseButton btn, bool down, float phys_x, float phys_y, bool ctrl,
                       bool shift);
    bool OnMouseDoubleClick(MouseButton btn, float phys_x, float phys_y);
    void OnMouseWheel(float delta_y, float phys_x, float phys_y, bool ctrl);
    void OnKey(std::uint32_t vk, bool down, bool ctrl, bool shift, bool alt);
    void OnChar(std::uint32_t codepoint);
    void OnDropFiles(std::vector<std::filesystem::path> paths);
    void OnTrayCommand(std::uint32_t command_id);

    void OpenTorrentFromPath(const std::filesystem::path& path);
    void OpenNextQueuedTorrentDrop();
    void HandleIncomingArgs(const std::vector<std::string>& args);
    void OpenMagnetWindow(std::string initial_text = {});
    void OpenCreateTorrentWindow(const std::filesystem::path& prefill_source = {});
    void OpenLabelWindow(bool is_category);
    void OpenRenameWindow(TorrentId torrent_id, std::string current_name,
                          std::optional<std::size_t> file_index = std::nullopt);
    void
    OpenOptionsWindow(TorrentOptionsDialog::Tab initial_tab = TorrentOptionsDialog::Tab::Limits);
    void OpenSettingsWindow(int initial_tab = -1);
    void OpenRemoveWindow(bool default_delete_files);
    bool EnsureSecondaryHost(SecondaryHost& host, const std::wstring& title, int width, int height,
                             Win32Callbacks callbacks, bool resizable, int min_width = 0,
                             int min_height = 0);
    void CloseSecondaryHost(SecondaryHost& host) noexcept;
    template <typename Dialog> void RenderDialogHost(SecondaryHost& host, Dialog& dialog);
    template <typename Dialog>
    Win32Callbacks MakeBaseDialogCallbacks(SecondaryHost& host, Dialog& dialog);
    void OpenAboutWindow();
    void OpenUpdateWindow(std::optional<GitHubReleaseInfo> preloaded = std::nullopt);
    void StartStartupUpdateCheck();
    void OpenStatisticsWindow();
    void OpenRssWindow();
    void OpenSearchWindow();
    void OpenHeaderColumnMenu(float x, float y);
    void OpenRowContextMenu(float x, float y);
    void OpenSpeedLimitMenu(float x, float y, bool upload_focus);
    void ScrollTableRowIntoView(std::size_t row_idx) noexcept;
    void AutoFitColumnWidth(std::size_t logical_col, const SessionSnapshot& snap);
    void RevealTorrentInExplorer(const TorrentSnapshot& t) noexcept;
    void OpenContentFile(const TorrentSnapshot& t, std::size_t file_index,
                         bool reveal_folder) noexcept;
    void SaveUiStateNow() const noexcept;
    void ApplyThemeMode(ThemeMode mode);
    void ApplyTheme(bool dark);
    void UpdateMainCursor();
    void AddTooltipZone(SkRect rect, std::string text);
    void PauseSelected();
    void ResumeSelected();
    void RemoveSelected(bool delete_files);
    void ExecuteContextAction(int action);
    void ExecutePostDownloadAction(PostDownloadAction action);
    [[nodiscard]] bool HasActiveDownloads() const noexcept;
    [[nodiscard]] float TableTopOffset() const noexcept {
        return (post_dl_sm_.IsCountdownActive() && table_rect_.height() > 64.0F) ? 32.0F : 0.0F;
    }
    [[nodiscard]] std::vector<const TorrentSnapshot*>
    FilteredAndSortedRows(const SessionSnapshot& snap) const;
    [[nodiscard]] const TorrentSnapshot* PrimarySelectedTorrent(const SessionSnapshot& snap) const;
    bool ApplyPendingDialogSubmissions();

    Win32Window window_;
    D3D12SkiaBackend backend_;
    std::unique_ptr<Session> session_;
    std::shared_ptr<const SessionSnapshot> snapshot_;
    std::unordered_map<TorrentId, TorrentState> prev_states_;

    ThemePalette palette_{ThemePalette::Dark()};
    ThemeMode theme_mode_{ThemeMode::System};
    ThemeMode pre_settings_theme_mode_{ThemeMode::System};
    bool dark_theme_{true};
    bool close_to_tray_{false};
    bool portable_{false};
    std::filesystem::path state_dir_;
    std::uint64_t last_crash_log_gen_{0};
    std::string last_clipboard_magnet_;

    SkFont font_body_;
    SkFont font_small_;
    SkFont font_header_;
    SkFont font_title_;

    YogaNode layout_root_;
    SkRect menubar_rect_{};
    SkRect toolbar_rect_{};
    SkRect sidebar_rect_{};
    SkRect table_rect_{};
    SkRect split_rect_{};
    SkRect inspector_rect_{};
    SkRect inspector_tab_strip_rect_{};
    SkRect statusbar_rect_{};

    struct SidebarLabelItem {
        std::string name;
        SkRect rect{};
    };

    SearchFilterBy filter_by_{SearchFilterBy::All};
    std::array<SkRect, 5> menu_item_rects_{};
    std::optional<std::size_t> open_menu_idx_;
    SkRect filter_by_btn_rect_{};
    SkRect status_alt_btn_rect_{};
    SkRect status_update_btn_rect_{};
    SkRect status_dl_rect_{};
    SkRect status_ul_rect_{};
    SkRect post_dl_exec_btn_{};
    SkRect post_dl_cancel_btn_{};
    PostDownloadStateMachine post_dl_sm_;
    bool sleep_inhibited_{false};
    bool sidebar_visible_{true};
    bool inspector_open_{true};
    bool drag_overlay_active_{false};
    std::string drag_overlay_hint_;
    bool sec_status_open_{true};
    bool sec_cats_open_{true};
    bool sec_tags_open_{true};
    bool sec_trackers_open_{true};
    SkRect sec_status_hdr_{};
    SkRect sec_cats_hdr_{};
    SkRect sec_tags_hdr_{};
    SkRect sec_trackers_hdr_{};

    std::vector<ToolbarButtonDef> toolbar_buttons_;
    std::vector<TooltipZone> tooltip_zones_;
    std::optional<TooltipZone> hovered_tooltip_;
    std::chrono::steady_clock::time_point tooltip_hover_since_{};
    DropdownState active_dropdown_;
    std::optional<TorrentId> dropdown_file_torrent_id_;
    std::vector<std::size_t> dropdown_file_indices_;
    TextInputState search_input_;
    SkRect search_rect_{};
    ScrollState sidebar_scroll_;
    std::vector<SkRect> sidebar_item_rects_;
    std::vector<SidebarLabelItem> sidebar_cat_rects_;
    std::vector<SidebarLabelItem> sidebar_tag_rects_;
    std::vector<SidebarLabelItem> sidebar_tracker_rects_;
    SkRect sidebar_add_cat_btn_{};
    SkRect sidebar_add_tag_btn_{};
    SidebarFilter active_filter_{SidebarFilter::All};
    std::string active_category_;
    std::string active_tag_;
    std::string active_tracker_;

    ScrollState table_scroll_;
    SkRect table_body_rect_{};
    std::array<float, kTableColumnCount> col_widths_{};
    std::array<float, kTableColumnCount> custom_col_widths_{};
    std::array<bool, kTableColumnCount> visible_cols_{kDefaultVisibleColumns};
    std::array<std::size_t, kTableColumnCount> column_order_{kDefaultColumnOrder};
    std::optional<std::size_t> resizing_col_;
    float resize_start_x_{0.0F};
    float resize_start_width_{0.0F};
    std::optional<std::size_t> dragging_col_;
    bool col_drag_active_{false};
    float col_drag_start_x_{0.0F};
    std::size_t col_drop_slot_{0};
    float col_drop_indicator_x_{0.0F};
    std::size_t sort_column_{1};
    bool sort_ascending_{true};
    std::unordered_set<TorrentId> selected_ids_;
    std::optional<TorrentId> last_anchor_id_;
    std::optional<TorrentId> focus_id_;

    SplitPaneState split_;
    InspectorTab inspector_tab_{InspectorTab::General};
    std::array<SkRect, 7> inspector_tab_rects_{};
    SkRect inspector_tab_bar_rect_{};
    SkRect inspector_seq_checkbox_rect_{};
    SkRect inspector_first_last_rect_{};
    SkRect inspector_super_seed_rect_{};
    ScrollState inspector_scroll_;
    SkRect inspector_scroll_rect_{};
    FileTreeModel content_tree_;
    std::optional<TorrentId> content_tree_torrent_id_;
    TextInputState content_filter_input_{"", "Filter files..."};
    SkRect content_filter_rect_{};
    SkRect content_all_btn_{};
    SkRect content_none_btn_{};
    std::vector<SkRect> file_chevron_rects_;
    std::vector<SkRect> file_checkbox_rects_;
    std::vector<SkRect> file_priority_rects_;
    std::vector<SkRect> file_row_rects_;
    std::optional<std::size_t> context_file_index_;
    std::vector<SidebarLabelItem> peer_row_rects_;
    std::string context_peer_address_;
    std::vector<SidebarLabelItem> tracker_row_rects_;
    std::string context_tracker_url_;
    std::vector<SidebarLabelItem> webseed_row_rects_;
    std::string context_webseed_url_;
    PeerSortColumn peer_sort_col_{PeerSortColumn::DownSpeed};
    bool peer_sort_asc_{false};
    std::optional<TrackerSortColumn> tracker_sort_col_;
    bool tracker_sort_asc_{false};
    WebSeedSortColumn webseed_sort_col_{WebSeedSortColumn::Url};
    bool webseed_sort_asc_{true};
    std::vector<SkRect> inspector_col_rects_;

    bool log_show_info_{true};
    bool log_show_warn_{true};
    bool log_show_error_{true};
    TextInputState log_filter_input_{"", "Filter log..."};
    SkRect log_info_btn_{};
    SkRect log_warn_btn_{};
    SkRect log_error_btn_{};
    SkRect log_filter_rect_{};
    SkRect log_copy_btn_{};
    SkRect log_save_btn_{};
    SkRect log_clear_btn_{};
    SkRect log_list_rect_{};
    std::optional<std::uint64_t> selected_log_seq_;

    std::unordered_map<TorrentId, SpeedChart> torrent_charts_;
    SpeedChart global_chart_;
    SpeedChart empty_chart_;
    bool speed_show_global_{true};
    SkRect speed_global_btn_{};
    SkRect speed_selected_btn_{};
    TaskbarProgressSummary last_taskbar_summary_{};
    std::chrono::steady_clock::time_point last_chart_sample_{};
    bool cursor_visible_{true};
    bool animations_enabled_{true};
    std::chrono::steady_clock::time_point last_anim_time_{};
    AnimatedFloat tab_indicator_x_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F, false};
    std::array<AnimatedFloat, 7> tab_hover_anim_{};
    AnimatedFloat sidebar_pill_y_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F, false};
    std::array<AnimatedFloat, 11> sidebar_hover_anim_{};
    std::array<AnimatedFloat, 11> toolbar_hover_anim_{};
    AnimatedFloat tooltip_fade_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat context_menu_reveal_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat seq_checkbox_anim_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat first_last_anim_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    AnimatedFloat super_seed_anim_{0.0F, 0.0F, AnimTiming::kFastLambda, 0.005F, false};
    std::vector<AnimatedFloat> file_check_anims_;
    std::optional<TorrentId> file_anim_torrent_id_;

    bool context_menu_open_{false};
    SkRect context_menu_rect_{};
    float context_menu_scroll_y_{0.0F};
    float context_menu_content_h_{0.0F};
    std::optional<std::size_t> context_menu_kbd_idx_;
    std::optional<std::size_t> dropdown_kbd_idx_;
    std::vector<ContextMenuItem> context_menu_items_;
    std::string context_sidebar_label_;
    std::vector<std::string> context_categories_;
    std::vector<std::string> context_tags_;

    AddTorrentDialog add_dialog_;
    std::string last_magnet_preview_uri_;
    CreateTorrentDialog create_dialog_;
    LabelDialog label_dialog_;
    TorrentOptionsDialog options_dialog_;
    SettingsDialog settings_dialog_;
    RemoveTorrentDialog remove_dialog_;
    AboutDialog about_dialog_;
    UpdateDialog update_dialog_;
    StatisticsDialog stats_dialog_;
    RssDialog rss_dialog_;
    SearchDialog search_dialog_;
    SecondaryHost add_host_;
    std::deque<std::filesystem::path> pending_torrent_drops_;
    SecondaryHost create_host_;
    SecondaryHost label_host_;
    SecondaryHost options_host_;
    SecondaryHost settings_host_;
    SecondaryHost remove_host_;
    SecondaryHost about_host_;
    SecondaryHost update_host_;
    std::jthread startup_update_worker_;
    mutable std::mutex startup_update_mutex_;
    std::optional<GitHubReleaseInfo> available_update_;
    SecondaryHost stats_host_;
    SecondaryHost rss_host_;
    SecondaryHost search_host_;
    std::vector<std::string> search_history_;
    std::filesystem::path ui_state_path_;

    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    bool allow_background_quit_{false};
    bool shutdown_done_{false};
};

} // namespace harbour
