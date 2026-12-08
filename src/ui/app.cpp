#include "ui/app.hpp"

#include "platform/file.hpp"
#include "torrent/torrent_meta.hpp"
#include "ui/piece_heatmap.hpp"
#include "ui/table_model.hpp"
#include "ui/widgets.hpp"

#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkRRect.h"
#include "include/core/SkTypeface.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <shellapi.h>

namespace harbour {

namespace {

constexpr float kTableHeaderH = 24.0F;
constexpr float kTableRowH = 24.0F;

[[nodiscard]] std::filesystem::path GetEnvPath(const wchar_t* name) {
    const DWORD len = GetEnvironmentVariableW(name, nullptr, 0);
    if (len == 0) {
        return {};
    }
    std::wstring buf(len, L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, buf.data(), len);
    if (copied == 0) {
        return {};
    }
    buf.resize(copied);
    return std::filesystem::path(buf);
}

[[nodiscard]] std::filesystem::path DefaultAppStateDir() {
    if (auto local = GetEnvPath(L"LOCALAPPDATA"); !local.empty()) {
        return local / "Harbour" / "state";
    }
    return std::filesystem::path("state");
}

[[nodiscard]] std::filesystem::path DefaultAppDownloadDir() {
    if (auto profile = GetEnvPath(L"USERPROFILE"); !profile.empty()) {
        return profile / "Downloads" / "Harbour";
    }
    return std::filesystem::path("downloads");
}

[[nodiscard]] std::wstring ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

[[nodiscard]] bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    auto it = std::search(
        haystack.begin(),
        haystack.end(),
        needle.begin(),
        needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }
    );
    return it != haystack.end();
}

[[nodiscard]] std::string_view TorrentStateText(TorrentState st) noexcept {
    switch (st) {
    case TorrentState::Checking:
        return "Checking";
    case TorrentState::FetchingMetadata:
        return "Metadata";
    case TorrentState::Downloading:
        return "Downloading";
    case TorrentState::Seeding:
        return "Seeding";
    case TorrentState::Queued:
        return "Queued";
    case TorrentState::Paused:
        return "Paused";
    case TorrentState::Error:
        return "Error";
    }
    return "Unknown";
}

[[nodiscard]] std::string_view PriorityText(FilePriority p) noexcept {
    switch (p) {
    case FilePriority::Skip:
        return "Skip";
    case FilePriority::Low:
        return "Low";
    case FilePriority::Normal:
        return "Normal";
    case FilePriority::High:
        return "High";
    }
    return "Normal";
}

[[nodiscard]] ColorRgba StateAccentColor(TorrentState st, const ThemePalette& palette) noexcept {
    switch (st) {
    case TorrentState::Downloading:
        return palette.status_downloading;
    case TorrentState::FetchingMetadata:
    case TorrentState::Checking:
    case TorrentState::Queued:
        return palette.status_warning;
    case TorrentState::Seeding:
        return palette.status_seeding;
    case TorrentState::Paused:
        return palette.status_paused;
    case TorrentState::Error:
        return palette.status_error;
    }
    return palette.accent_primary;
}

[[nodiscard]] IconId StateIcon(TorrentState st) noexcept {
    switch (st) {
    case TorrentState::Downloading:
        return IconId::ArrowDown;
    case TorrentState::Seeding:
        return IconId::ArrowUp;
    case TorrentState::Paused:
        return IconId::Pause;
    case TorrentState::Queued:
        return IconId::Clock;
    case TorrentState::FetchingMetadata:
    case TorrentState::Checking:
        return IconId::Refresh;
    case TorrentState::Error:
        return IconId::AlertTriangle;
    }
    return IconId::Layers;
}

[[nodiscard]] std::string ExtractTrackerHost(std::string_view url) {
    const std::size_t scheme = url.find("://");
    std::string_view rest = (scheme == std::string_view::npos) ? url : url.substr(scheme + 3U);
    const std::size_t slash = rest.find('/');
    if (slash != std::string_view::npos) {
        rest = rest.substr(0, slash);
    }
    if (!rest.empty() && rest.front() == '[') {
        const std::size_t rb = rest.find(']');
        if (rb != std::string_view::npos) {
            return std::string(rest.substr(0, rb + 1U));
        }
    }
    const std::size_t colon = rest.rfind(':');
    if (colon != std::string_view::npos) {
        rest = rest.substr(0, colon);
    }
    return std::string(rest);
}

[[nodiscard]] bool IsTorrentStalled(const TorrentSnapshot& t) noexcept {
    return (t.state == TorrentState::Downloading || t.state == TorrentState::Seeding) &&
           t.download_bps <= 1.0 && t.upload_bps <= 1.0;
}

} // namespace

HarbourApp::~HarbourApp() noexcept {
    Shutdown();
}

bool HarbourApp::Initialize(const std::vector<std::string>& initial_args) {
    SessionSettings initial_settings;
    initial_settings.state_dir = DefaultAppStateDir();
    initial_settings.download_dir = DefaultAppDownloadDir();

    session_ = std::make_unique<Session>(initial_settings);
    if (auto res = session_->Start(); !res) {
        return false;
    }

    const SessionSettings active_settings = session_->CurrentSettings();
    theme_mode_ = active_settings.theme_mode;
    pre_settings_theme_mode_ = theme_mode_;
    close_to_tray_ = active_settings.close_to_tray;
    dark_theme_ = (theme_mode_ == ThemeMode::System) ? SystemPrefersDarkTheme()
                                                     : (theme_mode_ == ThemeMode::Dark);
    palette_ = dark_theme_ ? ThemePalette::Dark() : ThemePalette::Light();

    ui_state_path_ = initial_settings.state_dir / "ui_state.dat";
    UiState restored_ui;
    if (auto loaded_ui = LoadUiState(ui_state_path_); loaded_ui.has_value()) {
        restored_ui = *loaded_ui;
        split_.bottom_height = restored_ui.split_bottom_height;
        inspector_open_ = restored_ui.inspector_open;
        sidebar_visible_ = restored_ui.sidebar_visible;
        sort_column_ = restored_ui.sort_column;
        sort_ascending_ = restored_ui.sort_ascending;
        custom_col_widths_ = restored_ui.custom_col_widths;
        visible_cols_ = restored_ui.visible_cols;
        visible_cols_[1] = true;
    }

    Win32Callbacks callbacks;
    callbacks.on_resize = [this](int width, int height, bool minimized) {
        if (!minimized && width > 0 && height > 0) {
            backend_.Resize(width, height);
            RebuildLayout();
            window_.RequestRedraw();
        }
    };
    callbacks.on_dpi_changed = [this](float) {
        RebuildLayout();
        window_.RequestRedraw();
    };
    callbacks.on_paint = [this]() { RenderFrame(); };
    callbacks.on_wake = [this]() { OnWakeFromSession(); };
    callbacks.on_cursor_tick = [this]() { OnCursorTick(); };
    callbacks.on_animation_tick = [this]() { RenderFrame(); };
    callbacks.on_system_settings_changed = [this]() {
        animations_enabled_ = Win32Window::SystemAnimationsEnabled();
        ApplyThemeMode(theme_mode_);
        RenderFrame();
    };
    callbacks.on_mouse_move = [this](float x, float y) { OnMouseMove(x, y); };
    callbacks.on_mouse_button =
        [this](MouseButton btn, bool down, float x, float y, bool ctrl, bool shift) {
            OnMouseButton(btn, down, x, y, ctrl, shift);
        };
    callbacks.on_mouse_wheel = [this](float delta, float x, float y, bool ctrl) {
        OnMouseWheel(delta, x, y, ctrl);
    };
    callbacks.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool alt) {
        OnKey(vk, down, ctrl, shift, alt);
    };
    callbacks.on_char = [this](std::uint32_t cp) { OnChar(cp); };
    callbacks.on_drop_files = [this](std::vector<std::filesystem::path> paths) {
        OnDropFiles(std::move(paths));
    };
    callbacks.on_ipc_args = [this](std::vector<std::string> args) {
        HandleIncomingArgs(args);
    };
    callbacks.on_tray_activate = [this]() { window_.RequestRedraw(); };
    callbacks.on_tray_command = [this](std::uint32_t cmd) { OnTrayCommand(cmd); };
    callbacks.on_close_requested = [this]() {
        return close_to_tray_ && !allow_background_quit_;
    };

    if (!window_.Create(L"Harbour", restored_ui.window_w, restored_ui.window_h, std::move(callbacks))) {
        return false;
    }
    if (restored_ui.has_window_rect) {
        window_.RestorePlacementState(WindowPlacementState{
            restored_ui.window_x,
            restored_ui.window_y,
            restored_ui.window_w,
            restored_ui.window_h,
            restored_ui.window_maximized
        });
    }
    window_.SetDarkTitleBar(dark_theme_);

    if (!backend_.Initialize(window_.Hwnd(), window_.ClientWidth(), window_.ClientHeight())) {
        return false;
    }
    InitFonts();

    search_input_.placeholder = "Filter torrents...";
    snapshot_ = session_->GetSnapshot();
    session_->SetSnapshotCallback([this]() { window_.PostWake(); });

    last_chart_sample_ = std::chrono::steady_clock::now();
    last_anim_time_ = last_chart_sample_;
    animations_enabled_ = Win32Window::SystemAnimationsEnabled();
    ResetCursorBlink();

    HandleIncomingArgs(initial_args);

    RebuildLayout();
    RenderFrame();
    return true;
}

int HarbourApp::Run() {
    const int code = window_.RunMessageLoop();
    Shutdown();
    return code;
}

void HarbourApp::Shutdown() noexcept {
    if (shutdown_done_) {
        return;
    }
    shutdown_done_ = true;
    SaveUiStateNow();
    CloseSecondaryHost(add_host_);
    CloseSecondaryHost(create_host_);
    CloseSecondaryHost(label_host_);
    CloseSecondaryHost(options_host_);
    CloseSecondaryHost(settings_host_);
    CloseSecondaryHost(remove_host_);
    if (session_) {
        session_->SetSnapshotCallback({});
        session_->Stop();
        session_.reset();
    }
    backend_.Shutdown();
    window_.Destroy();
}

void HarbourApp::InitFonts() {
    sk_sp<SkFontMgr> fm = backend_.FontMgr();
    sk_sp<SkTypeface> regular;
    sk_sp<SkTypeface> semibold;
    sk_sp<SkTypeface> bold;
    if (fm) {
        regular = fm->matchFamilyStyle("Segoe UI", SkFontStyle::Normal());
        semibold = fm->matchFamilyStyle(
            "Segoe UI",
            SkFontStyle(SkFontStyle::kSemiBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant)
        );
        bold = fm->matchFamilyStyle("Segoe UI", SkFontStyle::Bold());
        if (!regular) {
            regular = fm->legacyMakeTypeface(nullptr, SkFontStyle::Normal());
        }
        if (!semibold) {
            semibold = regular;
        }
        if (!bold) {
            bold = regular;
        }
    }
    font_body_ = SkFont(regular, 13.0F);
    font_body_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font_small_ = SkFont(regular, 12.0F);
    font_small_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font_header_ = SkFont(semibold, 12.0F);
    font_header_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font_title_ = SkFont(semibold, 15.0F);
    font_title_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
}

void HarbourApp::RebuildLayout() {
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    layout_root_.ClearChildren();
    layout_root_.SetFlexDirection(YGFlexDirectionColumn);

    auto menubar = std::make_unique<YogaNode>();
    menubar->SetHeight(24.0F);
    auto* menubar_ptr = layout_root_.AddChild(std::move(menubar));

    auto toolbar = std::make_unique<YogaNode>();
    toolbar->SetHeight(44.0F);
    auto* toolbar_ptr = layout_root_.AddChild(std::move(toolbar));

    auto body = std::make_unique<YogaNode>();
    body->SetFlexDirection(YGFlexDirectionRow);
    body->SetFlexGrow(1.0F);

    YogaNode* sidebar_ptr = nullptr;
    if (sidebar_visible_) {
        auto sidebar = std::make_unique<YogaNode>();
        sidebar->SetWidth(216.0F);
        sidebar_ptr = body->AddChild(std::move(sidebar));
    }

    auto content = std::make_unique<YogaNode>();
    content->SetFlexDirection(YGFlexDirectionColumn);
    content->SetFlexGrow(1.0F);

    auto table = std::make_unique<YogaNode>();
    table->SetFlexGrow(1.0F);
    auto* table_ptr = content->AddChild(std::move(table));

    YogaNode* split_ptr = nullptr;
    YogaNode* inspector_ptr = nullptr;
    YogaNode* tab_strip_ptr = nullptr;
    if (inspector_open_) {
        auto split = std::make_unique<YogaNode>();
        split->SetHeight(4.0F);
        split_ptr = content->AddChild(std::move(split));

        auto inspector = std::make_unique<YogaNode>();
        inspector->SetHeight(split_.bottom_height);
        inspector_ptr = content->AddChild(std::move(inspector));
    }
    auto tab_strip = std::make_unique<YogaNode>();
    tab_strip->SetHeight(26.0F);
    tab_strip_ptr = content->AddChild(std::move(tab_strip));

    body->AddChild(std::move(content));
    layout_root_.AddChild(std::move(body));

    auto statusbar = std::make_unique<YogaNode>();
    statusbar->SetHeight(24.0F);
    auto* statusbar_ptr = layout_root_.AddChild(std::move(statusbar));

    layout_root_.Calculate(logical_w, logical_h);

    menubar_rect_ = ToSkRect(menubar_ptr->AbsoluteRect());
    toolbar_rect_ = ToSkRect(toolbar_ptr->AbsoluteRect());
    sidebar_rect_ = sidebar_ptr != nullptr ? ToSkRect(sidebar_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    table_rect_ = ToSkRect(table_ptr->AbsoluteRect());
    split_rect_ = split_ptr != nullptr ? ToSkRect(split_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    inspector_rect_ = inspector_ptr != nullptr ? ToSkRect(inspector_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    inspector_tab_strip_rect_ =
        tab_strip_ptr != nullptr ? ToSkRect(tab_strip_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    statusbar_rect_ = ToSkRect(statusbar_ptr->AbsoluteRect());
}

void HarbourApp::OnWakeFromSession() {
    if (!session_) {
        return;
    }
    snapshot_ = session_->GetSnapshot();
    const auto notices = session_->PopCompletionNotices();
    if (!notices.empty()) {
        const bool show_balloon = session_->CurrentSettings().completion.notify_on_complete;
        for (const auto& notice : notices) {
            if (show_balloon) {
                window_.ShowTrayBalloon(L"Download Complete", ToWide(notice.name));
            }
        }
    }
    if (snapshot_) {
        for (const auto& t : snapshot_->torrents) {
            prev_states_[t.id] = t.state;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_chart_sample_ >= std::chrono::milliseconds(900)) {
            std::unordered_set<TorrentId> live_ids;
            live_ids.reserve(snapshot_->torrents.size());
            for (const auto& t : snapshot_->torrents) {
                live_ids.insert(t.id);
                torrent_charts_[t.id].PushSample(
                    static_cast<std::uint64_t>(std::max(0.0, t.download_bps)),
                    static_cast<std::uint64_t>(std::max(0.0, t.upload_bps))
                );
            }
            for (auto it = torrent_charts_.begin(); it != torrent_charts_.end();) {
                if (!live_ids.contains(it->first)) {
                    it = torrent_charts_.erase(it);
                } else {
                    ++it;
                }
            }
            last_chart_sample_ = now;
        }
    }
    window_.RequestRedraw();
    if (add_host_.active) {
        add_host_.window.RequestRedraw();
    }
    if (settings_host_.active) {
        settings_host_.window.RequestRedraw();
    }
    if (create_host_.active) {
        create_host_.window.RequestRedraw();
    }
}

void HarbourApp::RenderFrame() {
    if (window_.IsMinimized() || !backend_.IsReady()) {
        return;
    }
    SkCanvas* canvas = backend_.BeginFrame();
    if (canvas == nullptr) {
        return;
    }

    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    const auto now = std::chrono::steady_clock::now();
    UpdateAnimationTargets();
    const float dt = window_.IsAnimationActive()
                         ? std::chrono::duration<float>(now - last_anim_time_).count()
                         : 0.016F;
    last_anim_time_ = now;
    const bool anim_active = StepAnimations(dt);

    canvas->save();
    canvas->scale(dpi, dpi);
    canvas->clear(ToSkColor(palette_.bg_surface));

    const SessionSnapshot empty_snap;
    const SessionSnapshot& snap = snapshot_ ? *snapshot_ : empty_snap;

    tooltip_zones_.clear();
    DrawMenuBar(canvas, menubar_rect_);
    DrawToolbar(canvas, toolbar_rect_);

    if (sidebar_visible_) {
        DrawSidebar(canvas, sidebar_rect_, snap.torrents);
    }
    const auto rows = FilteredAndSortedRows(snap);
    DrawTorrentTable(canvas, table_rect_, rows);
    if (inspector_open_) {
        DrawSplitHandle(
            canvas, split_rect_, split_.dragging || split_rect_.contains(mouse_x_, mouse_y_), palette_
        );
        DrawInspector(canvas, inspector_rect_, PrimarySelectedTorrent(snap));
    }
    DrawInspectorTabStrip(canvas, inspector_tab_strip_rect_);

    DrawStatusBar(canvas, statusbar_rect_, snap);

    if (context_menu_open_) {
        context_menu_reveal_.SetTarget(1.0F);
        harbour::DrawContextMenu(
            canvas,
            context_menu_rect_,
            context_menu_items_,
            mouse_x_,
            mouse_y_,
            font_body_,
            palette_,
            context_menu_reveal_.current
        );
        tooltip_fade_.Snap(0.0F);
    } else if (active_dropdown_.open) {
        DrawDropdownPopup(canvas, active_dropdown_, mouse_x_, mouse_y_, font_small_, palette_);
        tooltip_fade_.Snap(0.0F);
    } else if (hovered_tooltip_.has_value() &&
               (now - tooltip_hover_since_) >= std::chrono::milliseconds(400)) {
        tooltip_fade_.SetTarget(1.0F);
        DrawTooltip(
            canvas,
            ToSkRect(hovered_tooltip_->rect),
            logical_w,
            logical_h,
            hovered_tooltip_->text,
            font_small_,
            palette_,
            tooltip_fade_.current
        );
    } else {
        tooltip_fade_.Snap(0.0F);
    }

    canvas->restore();
    backend_.EndFrame();
    const bool keep_animating =
        anim_active || seq_checkbox_anim_.IsActive() ||
        std::any_of(file_check_anims_.begin(), file_check_anims_.end(), [](const auto& a) {
            return a.IsActive();
        });
    window_.SetAnimationActive(keep_animating);
}

void HarbourApp::DrawMenuBar(SkCanvas* canvas, SkRect area) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.left(), area.bottom() - 0.5F, area.right(), area.bottom() - 0.5F, sep);

    static constexpr std::array<std::string_view, 5> kMenuLabels{"File", "Edit", "View", "Tools", "Help"};
    float x = area.left() + 4.0F;
    for (std::size_t i = 0; i < kMenuLabels.size(); ++i) {
        const float tw = font_body_.measureText(
            kMenuLabels[i].data(), kMenuLabels[i].size(), SkTextEncoding::kUTF8
        );
        const float w = std::ceil(tw) + 16.0F;
        menu_item_rects_[i] = SkRect::MakeXYWH(x, area.top() + 1.0F, w, area.height() - 2.0F);
        const bool active = (context_menu_open_ && open_menu_idx_.has_value() && *open_menu_idx_ == i);
        const bool hovered = menu_item_rects_[i].contains(mouse_x_, mouse_y_);
        if (active || hovered) {
            SkPaint hl;
            hl.setColor(ToSkColor(active ? palette_.bg_selected : palette_.bg_elevated));
            canvas->drawRect(menu_item_rects_[i], hl);
        }
        DrawTextBox(
            canvas,
            kMenuLabels[i],
            font_body_,
            active ? palette_.text_on_accent : palette_.text_primary,
            menu_item_rects_[i],
            TextAlign::Center,
            false
        );
        x += w + 2.0F;
    }
}

void HarbourApp::DrawToolbar(SkCanvas* canvas, SkRect area) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.left(), area.bottom() - 0.5F, area.right(), area.bottom() - 0.5F, sep);

    const bool has_sel = !selected_ids_.empty();
    toolbar_buttons_ = {
        {IconId::Magnet, "Add Torrent Link (Ctrl+M)", 0, {}, false, true, palette_.icon_blue},
        {IconId::FilePlus, "Add Torrent File (Ctrl+O)", 0, {}, false, true, palette_.icon_blue},
        {IconId::Trash, "Remove (Del)", 0, {}, false, has_sel, palette_.icon_red},
        {IconId::Play, "Resume", 1, {}, false, has_sel, palette_.icon_green},
        {IconId::Pause, "Pause", 1, {}, false, has_sel, palette_.icon_orange},
        {IconId::ArrowUp, "Move Up in Queue", 2, {}, false, has_sel, palette_.icon_blue},
        {IconId::ArrowDown, "Move Down in Queue", 2, {}, false, has_sel, palette_.icon_blue},
        {IconId::Settings, "Options", 3, {}, false, true, palette_.icon_blue},
        {IconId::PackagePlus, "Create Torrent (Ctrl+N)", 3, {}, false, true, palette_.icon_purple},
    };

    float x = area.left() + 8.0F;
    constexpr float kBtnSize = 34.0F;
    const float btn_y = area.top() + (area.height() - kBtnSize) * 0.5F;
    std::uint8_t prev_group = 0;
    for (std::size_t i = 0; i < toolbar_buttons_.size(); ++i) {
        auto& btn = toolbar_buttons_[i];
        if (i > 0 && btn.group != prev_group) {
            x += 4.0F;
            SkPaint div;
            div.setColor(ToSkColor(palette_.border_strong));
            canvas->drawLine(x, area.top() + 8.0F, x, area.bottom() - 8.0F, div);
            x += 6.0F;
            prev_group = btn.group;
        }
        btn.rect = SkRect::MakeXYWH(x, btn_y, kBtnSize, kBtnSize);
        const bool is_hovered = btn.rect.contains(mouse_x_, mouse_y_);
        toolbar_hover_anim_[i].SetTarget((is_hovered && btn.enabled) ? 1.0F : 0.0F);
        DrawIconButton(
            canvas,
            btn.rect,
            btn.icon,
            palette_,
            is_hovered,
            false,
            btn.enabled,
            btn.primary,
            toolbar_hover_anim_[i].current,
            btn.icon_color
        );
        AddTooltipZone(btn.rect, btn.tooltip);
        x += kBtnSize + 4.0F;
    }

    constexpr float kCtrlH = 28.0F;
    const float ctrl_y = area.top() + (area.height() - kCtrlH) * 0.5F;
    constexpr float kFilterByBtnW = 92.0F;
    constexpr float kFilterByLabelW = 58.0F;
    constexpr float kSearchW = 220.0F;
    const float right_edge = area.right() - 8.0F;
    filter_by_btn_rect_ = SkRect::MakeXYWH(right_edge - kFilterByBtnW, ctrl_y, kFilterByBtnW, kCtrlH);
    const SkRect filter_lbl_rect =
        SkRect::MakeXYWH(filter_by_btn_rect_.left() - kFilterByLabelW - 4.0F, ctrl_y, kFilterByLabelW, kCtrlH);
    search_rect_ = SkRect::MakeXYWH(filter_lbl_rect.left() - kSearchW - 8.0F, ctrl_y, kSearchW, kCtrlH);

    if (search_rect_.left() > x + 16.0F) {
        DrawSearchInput(canvas, search_rect_, search_input_, font_small_, palette_, cursor_visible_, true);
        AddTooltipZone(search_rect_, "Filter visible torrents (Ctrl+F)");
        DrawTextBox(canvas, "Filter by", font_small_, palette_.text_secondary, filter_lbl_rect, TextAlign::Right, false);
        std::string_view by_label = "Name";
        if (filter_by_ == SearchFilterBy::Category) by_label = "Category";
        else if (filter_by_ == SearchFilterBy::Tracker) by_label = "Tracker";
        else if (filter_by_ == SearchFilterBy::SavePath) by_label = "Save Path";
        DrawDropdownTrigger(
            canvas,
            filter_by_btn_rect_,
            by_label,
            font_small_,
            palette_,
            filter_by_btn_rect_.contains(mouse_x_, mouse_y_),
            active_dropdown_.open && active_dropdown_.id == 1,
            true
        );
        AddTooltipZone(filter_by_btn_rect_, "Choose which field the search box filters");
    } else {
        search_rect_ = SkRect::MakeEmpty();
        filter_by_btn_rect_ = SkRect::MakeEmpty();
    }
}

void HarbourApp::DrawSidebar(
    SkCanvas* canvas,
    SkRect area,
    const std::vector<TorrentSnapshot>& all
) {
    const SkRect frame = area;
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_sidebar));
    canvas->drawRect(frame, bg);

    SkPaint sep;
    sep.setStyle(SkPaint::kStroke_Style);
    sep.setStrokeWidth(1.0F);
    sep.setColor(ToSkColor(palette_.border_strong));
    canvas->drawRect(frame.makeInset(0.5F, 0.5F), sep);

    std::array<std::size_t, 11> counts{};
    counts[0] = all.size();
    std::size_t uncat_count = 0;
    std::size_t untagged_count = 0;
    std::size_t trackerless_count = 0;
    std::size_t tracker_err_count = 0;
    std::map<std::string, std::size_t> tracker_host_counts;

    for (const auto& t : all) {
        if (t.state == TorrentState::Downloading || t.state == TorrentState::FetchingMetadata) ++counts[1];
        if (t.state == TorrentState::Seeding) ++counts[2];
        if (t.progress >= 0.9999 && t.wanted_bytes > 0) ++counts[3];
        if (t.state != TorrentState::Paused && t.state != TorrentState::Error) ++counts[4];
        if (t.state == TorrentState::Paused) ++counts[5];
        if (t.download_bps > 1.0 || t.upload_bps > 1.0) ++counts[6];
        else ++counts[7];
        if (IsTorrentStalled(t)) ++counts[8];
        if (t.state == TorrentState::Checking) ++counts[9];
        if (t.state == TorrentState::Error) ++counts[10];

        if (t.category.empty()) ++uncat_count;
        if (t.tags.empty()) ++untagged_count;
        if (t.trackers.empty()) {
            ++trackerless_count;
        } else {
            bool has_err = false;
            std::set<std::string> hosts;
            for (const auto& tr : t.trackers) {
                if (tr.status != "Working" && tr.status != "Pending" && !tr.status.empty()) {
                    has_err = true;
                }
                const std::string host = ExtractTrackerHost(tr.url);
                if (!host.empty()) hosts.insert(host);
            }
            if (has_err) ++tracker_err_count;
            for (const auto& h : hosts) {
                ++tracker_host_counts[h];
            }
        }
    }

    static constexpr std::array<std::string_view, 11> kNames{
        "All", "Downloading", "Seeding", "Completed", "Resumed",
        "Paused", "Active", "Inactive", "Stalled", "Checking", "Errored"
    };
    static constexpr std::array<IconId, 11> kIcons{
        IconId::Layers, IconId::ArrowDown, IconId::ArrowUp, IconId::CheckCircle, IconId::Play,
        IconId::Pause, IconId::ArrowUpDown, IconId::ArrowUpDown, IconId::Clock, IconId::Refresh, IconId::AlertTriangle
    };
    const std::array<ColorRgba, 11> kIconCols{
        palette_.icon_blue, palette_.icon_green, palette_.icon_blue, palette_.icon_purple, palette_.icon_green,
        palette_.icon_orange, palette_.icon_teal, palette_.icon_red, palette_.icon_teal, palette_.icon_green, palette_.icon_red
    };

    const SessionSettings cur_cfg = session_ ? session_->CurrentSettings() : SessionSettings{};
    constexpr float kRowH = 22.0F;
    constexpr float kHdrH = 22.0F;

    float est_h = 8.0F + kHdrH * 4.0F;
    if (sec_status_open_) est_h += static_cast<float>(kNames.size()) * kRowH;
    if (sec_cats_open_) est_h += static_cast<float>(2U + cur_cfg.categories.size()) * kRowH;
    if (sec_tags_open_) est_h += static_cast<float>(2U + cur_cfg.tags.size()) * kRowH;
    if (sec_trackers_open_) est_h += static_cast<float>(3U + tracker_host_counts.size()) * kRowH;
    sidebar_scroll_.SetBounds(est_h, frame.height());

    canvas->save();
    canvas->clipRect(frame);

    sidebar_item_rects_.clear();
    sidebar_cat_rects_.clear();
    sidebar_tag_rects_.clear();
    sidebar_tracker_rects_.clear();

    float y = frame.top() + 4.0F - sidebar_scroll_.offset_y;

    auto draw_section_hdr = [&](std::string_view title, bool is_open, SkRect& out_hdr, bool with_plus, SkRect* out_plus) {
        out_hdr = SkRect::MakeXYWH(frame.left(), y, with_plus ? (frame.width() - 24.0F) : frame.width(), kHdrH);
        DrawIcon(
            canvas,
            is_open ? IconId::ChevronDown : IconId::ChevronRight,
            SkRect::MakeXYWH(frame.left() + 6.0F, y + 5.0F, 12.0F, 12.0F),
            palette_.text_secondary,
            1.5F
        );
        DrawTextBox(
            canvas,
            title,
            font_header_,
            palette_.text_primary,
            SkRect::MakeLTRB(frame.left() + 20.0F, y, out_hdr.right(), y + kHdrH),
            TextAlign::Left,
            false
        );
        if (with_plus && out_plus != nullptr) {
            *out_plus = SkRect::MakeXYWH(frame.right() - 22.0F, y + 2.0F, 18.0F, 18.0F);
            DrawIcon(
                canvas,
                IconId::Plus,
                SkRect::MakeXYWH(out_plus->left() + 2.0F, out_plus->top() + 2.0F, 14.0F, 14.0F),
                out_plus->contains(mouse_x_, mouse_y_) ? palette_.accent_primary : palette_.text_secondary,
                1.5F
            );
            AddTooltipZone(
                *out_plus,
                out_plus == &sidebar_add_cat_btn_ ? "Add Category" : "Add Tag"
            );
        }
        y += kHdrH;
    };

    auto draw_tree_row = [&](std::string_view label, std::size_t count, IconId ic, ColorRgba ic_col, bool selected, SkRect& out_rect) {
        out_rect = SkRect::MakeXYWH(frame.left() + 1.0F, y, frame.width() - 2.0F, kRowH);
        const bool hovered = out_rect.contains(mouse_x_, mouse_y_);
        if (selected) {
            SkPaint fill;
            fill.setColor(ToSkColor(palette_.bg_selected));
            canvas->drawRect(out_rect, fill);
        } else if (hovered) {
            SkPaint fill;
            fill.setColor(ToSkColor(palette_.bg_elevated));
            canvas->drawRect(out_rect, fill);
        }
        DrawIcon(
            canvas,
            ic,
            SkRect::MakeXYWH(frame.left() + 12.0F, y + 4.0F, 14.0F, 14.0F),
            selected ? palette_.text_on_accent : ic_col,
            1.5F
        );
        const std::string text = std::format("{} ({})", label, count);
        const SkRect text_r = SkRect::MakeLTRB(frame.left() + 30.0F, y, frame.right() - 6.0F, y + kRowH);
        DrawTextBox(
            canvas,
            text,
            font_small_,
            selected ? palette_.text_on_accent : palette_.text_primary,
            text_r,
            TextAlign::Left,
            true
        );
        if (font_small_.measureText(text.data(), text.size(), SkTextEncoding::kUTF8) > text_r.width()) {
            AddTooltipZone(out_rect, text);
        }
        y += kRowH;
    };

    draw_section_hdr("Status", sec_status_open_, sec_status_hdr_, false, nullptr);
    if (sec_status_open_) {
        for (std::size_t i = 0; i < kNames.size(); ++i) {
            SkRect r{};
            const bool selected = (static_cast<std::size_t>(active_filter_) == i);
            draw_tree_row(kNames[i], counts[i], kIcons[i], kIconCols[i], selected, r);
            sidebar_item_rects_.push_back(r);
        }
    }

    y += 4.0F;
    draw_section_hdr("Categories", sec_cats_open_, sec_cats_hdr_, true, &sidebar_add_cat_btn_);
    if (sec_cats_open_) {
        SkRect all_r{};
        draw_tree_row(
            "All", all.size(), IconId::Layers, palette_.icon_blue,
            active_filter_ == SidebarFilter::Category && active_category_.empty(), all_r
        );
        sidebar_cat_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect uncat_r{};
        draw_tree_row(
            "Uncategorized", uncat_count, IconId::FileText, palette_.icon_blue,
            active_filter_ == SidebarFilter::Uncategorized, uncat_r
        );
        sidebar_cat_rects_.push_back(SidebarLabelItem{"__uncat__", uncat_r});

        for (const auto& cat : cur_cfg.categories) {
            std::size_t cnt = 0;
            for (const auto& t : all) {
                if (t.category == cat.name) ++cnt;
            }
            SkRect r{};
            draw_tree_row(
                cat.name, cnt, IconId::Folder, palette_.icon_blue,
                active_filter_ == SidebarFilter::Category && active_category_ == cat.name, r
            );
            sidebar_cat_rects_.push_back(SidebarLabelItem{cat.name, r});
        }
    }

    y += 4.0F;
    draw_section_hdr("Tags", sec_tags_open_, sec_tags_hdr_, true, &sidebar_add_tag_btn_);
    if (sec_tags_open_) {
        SkRect all_r{};
        draw_tree_row(
            "All", all.size(), IconId::Layers, palette_.icon_blue,
            active_filter_ == SidebarFilter::Tag && active_tag_.empty(), all_r
        );
        sidebar_tag_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect untag_r{};
        draw_tree_row(
            "Untagged", untagged_count, IconId::Tag, palette_.icon_blue,
            active_filter_ == SidebarFilter::Untagged, untag_r
        );
        sidebar_tag_rects_.push_back(SidebarLabelItem{"__untagged__", untag_r});

        for (const auto& tag : cur_cfg.tags) {
            std::size_t cnt = 0;
            for (const auto& t : all) {
                if (std::ranges::find(t.tags, tag) != t.tags.end()) ++cnt;
            }
            SkRect r{};
            draw_tree_row(
                tag, cnt, IconId::Tag, palette_.icon_teal,
                active_filter_ == SidebarFilter::Tag && active_tag_ == tag, r
            );
            sidebar_tag_rects_.push_back(SidebarLabelItem{tag, r});
        }
    }

    y += 4.0F;
    draw_section_hdr("Trackers", sec_trackers_open_, sec_trackers_hdr_, false, nullptr);
    if (sec_trackers_open_) {
        SkRect all_r{};
        draw_tree_row(
            "All", all.size(), IconId::Globe, palette_.icon_blue,
            active_filter_ == SidebarFilter::TrackerHost && active_tracker_.empty(), all_r
        );
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect tless_r{};
        draw_tree_row(
            "Trackerless", trackerless_count, IconId::Globe, palette_.text_muted,
            active_filter_ == SidebarFilter::Trackerless, tless_r
        );
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__trackerless__", tless_r});

        SkRect err_r{};
        draw_tree_row(
            "Error", tracker_err_count, IconId::AlertTriangle, palette_.icon_red,
            active_filter_ == SidebarFilter::TrackerError, err_r
        );
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__error__", err_r});

        for (const auto& [host, cnt] : tracker_host_counts) {
            SkRect r{};
            draw_tree_row(
                host, cnt, IconId::Globe, palette_.icon_blue,
                active_filter_ == SidebarFilter::TrackerHost && active_tracker_ == host, r
            );
            sidebar_tracker_rects_.push_back(SidebarLabelItem{host, r});
        }
    }

    canvas->restore();
}

void HarbourApp::DrawTorrentTable(
    SkCanvas* canvas,
    SkRect area,
    std::vector<const TorrentSnapshot*> rows
) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_canvas));
    canvas->drawRect(area, bg);

    const SkRect header_rect = SkRect::MakeXYWH(area.left(), area.top(), area.width(), kTableHeaderH);
    SkPaint hdr_bg;
    hdr_bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(header_rect, hdr_bg);

    static constexpr std::array<std::string_view, kTableColumnCount> kCols{
        "#", "Name", "Size", "Progress", "Status", "Seeds",
        "Peers", "Down Speed", "Up Speed", "ETA", "Ratio", "Category"
    };
    const auto fitted = ComputeTableColumnWidths(
        std::max(0.0F, area.width() - 8.0F), custom_col_widths_, visible_cols_
    );
    col_widths_.assign(fitted.begin(), fitted.end());

    std::vector<float> col_dividers;
    col_dividers.reserve(kCols.size());
    std::optional<std::size_t> last_visible_col;
    for (std::size_t c = 0; c < kCols.size(); ++c) {
        if (col_widths_[c] > 0.0F) {
            last_visible_col = c;
        }
    }

    SkFontMetrics header_metrics{};
    font_header_.getMetrics(&header_metrics);
    const float header_text_h = header_metrics.fDescent - header_metrics.fAscent;
    const float header_baseline_y =
        header_rect.top() + (kTableHeaderH - header_text_h) * 0.5F - header_metrics.fAscent;
    const float header_cap_h = header_metrics.fCapHeight > 0.0F ? header_metrics.fCapHeight
                                                                : (-header_metrics.fAscent * 0.7F);
    const float chevron_center_y = header_baseline_y - header_cap_h * 0.5F;

    float cx = area.left() + 4.0F;
    for (std::size_t c = 0; c < kCols.size(); ++c) {
        if (col_widths_[c] <= 0.0F) {
            continue;
        }
        const bool is_sorted = (sort_column_ == c);
        const float cell_w = std::max(0.0F, col_widths_[c] - 8.0F);
        const SkRect cell = SkRect::MakeXYWH(cx + 4.0F, header_rect.top(), cell_w, kTableHeaderH);
        const ColorRgba label_color =
            is_sorted ? palette_.text_primary : palette_.text_secondary;
        if (is_sorted && cell_w >= 28.0F) {
            constexpr float kIconSize = 11.0F;
            constexpr float kIconGap = 4.0F;
            const float label_w = font_header_.measureText(
                kCols[c].data(), kCols[c].size(), SkTextEncoding::kUTF8
            );
            const float icon_x =
                std::min(cell.right() - kIconSize, cell.left() + label_w + kIconGap);
            const SkRect text_rect = SkRect::MakeXYWH(
                cell.left(), header_rect.top(), std::max(0.0F, cell_w - kIconGap - kIconSize), kTableHeaderH
            );
            DrawTextBox(
                canvas,
                kCols[c],
                font_header_,
                label_color,
                text_rect,
                TextAlign::Left,
                true
            );
            const SkRect icon_box = SkRect::MakeXYWH(
                icon_x,
                chevron_center_y - kIconSize * 0.5F,
                kIconSize,
                kIconSize
            );
            DrawIcon(
                canvas,
                sort_ascending_ ? IconId::ChevronUp : IconId::ChevronDown,
                icon_box,
                palette_.accent_primary,
                1.5F
            );
        } else {
            DrawTextBox(
                canvas,
                kCols[c],
                font_header_,
                label_color,
                cell,
                TextAlign::Left,
                true
            );
        }
        AddTooltipZone(
            SkRect::MakeXYWH(cx, header_rect.top(), col_widths_[c], kTableHeaderH),
            std::string(kCols[c]) + " — Click to sort; right-click to configure columns"
        );
        cx += col_widths_[c];
        if (last_visible_col.has_value() && c != *last_visible_col) {
            col_dividers.push_back(cx);
        }
    }

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    for (float div_x : col_dividers) {
        canvas->drawLine(div_x, header_rect.top() + 2.0F, div_x, header_rect.bottom() - 2.0F, sep);
    }
    canvas->drawLine(area.left(), header_rect.bottom(), area.right(), header_rect.bottom(), sep);

    const SkRect body_rect =
        SkRect::MakeLTRB(area.left(), header_rect.bottom(), area.right(), area.bottom());
    table_scroll_.SetBounds(static_cast<float>(rows.size()) * kTableRowH, body_rect.height());

    if (rows.empty()) {
        const float mid_y = body_rect.centerY();
        DrawTextBox(
            canvas,
            "No torrents in this view",
            font_title_,
            palette_.text_primary,
            SkRect::MakeXYWH(body_rect.left() + 24.0F, mid_y - 26.0F, body_rect.width() - 48.0F, 22.0F),
            TextAlign::Center,
            true
        );
        constexpr std::string_view kPre = "Drop a .torrent file, or press ";
        constexpr std::string_view kMid = " / ";
        const float pre_w = font_small_.measureText(kPre.data(), kPre.size(), SkTextEncoding::kUTF8);
        const float mid_w = font_small_.measureText(kMid.data(), kMid.size(), SkTextEncoding::kUTF8);
        const float k1_w = std::max(
            22.0F, font_small_.measureText("Ctrl+O", 6, SkTextEncoding::kUTF8) + 12.0F
        );
        const float k2_w = std::max(
            22.0F, font_small_.measureText("Ctrl+M", 6, SkTextEncoding::kUTF8) + 12.0F
        );
        const float total_sub_w = pre_w + k1_w + mid_w + k2_w;
        float sx = body_rect.centerX() - total_sub_w * 0.5F;
        const float sub_y = mid_y + 4.0F;
        DrawTextBox(
            canvas, kPre, font_small_, palette_.text_muted, SkRect::MakeXYWH(sx, sub_y, pre_w, 22.0F)
        );
        sx += pre_w;
        sx += DrawKeycap(canvas, sx, sub_y + 1.0F, "Ctrl+O", font_small_, palette_);
        DrawTextBox(
            canvas, kMid, font_small_, palette_.text_muted, SkRect::MakeXYWH(sx, sub_y, mid_w, 22.0F)
        );
        sx += mid_w;
        (void)DrawKeycap(canvas, sx, sub_y + 1.0F, "Ctrl+M", font_small_, palette_);
    } else {
        const auto vis = ComputeVisibleRows(
            rows.size(), kTableRowH, table_scroll_.offset_y, body_rect.height()
        );

        canvas->save();
        canvas->clipRect(body_rect);
        for (std::size_t idx = vis.first; idx < vis.last_exclusive; ++idx) {
            const TorrentSnapshot* t = rows[idx];
            const float ry = body_rect.top() + static_cast<float>(idx) * kTableRowH - table_scroll_.offset_y;
            const SkRect row_rect = SkRect::MakeXYWH(body_rect.left(), ry, body_rect.width(), kTableRowH);
            const bool is_selected = selected_ids_.contains(t->id);
            const bool is_hovered = row_rect.contains(mouse_x_, mouse_y_);

            if (is_selected || is_hovered) {
                SkPaint rbg;
                rbg.setColor(ToSkColor(is_selected ? palette_.bg_selected : palette_.bg_elevated));
                canvas->drawRect(row_rect, rbg);
            }

            const ColorRgba accent = StateAccentColor(t->state, palette_);
            const ColorRgba primary_fg = is_selected ? palette_.text_on_accent : accent;
            const ColorRgba secondary_fg = is_selected ? palette_.text_on_accent : accent;
            const ColorRgba muted_fg = is_selected ? palette_.text_on_accent : palette_.text_muted;

            float x = area.left() + 4.0F;
            auto cell_at = [&](std::size_t c) {
                if (col_widths_[c] <= 0.0F) {
                    return SkRect::MakeEmpty();
                }
                const SkRect r =
                    SkRect::MakeXYWH(x + 4.0F, ry, std::max(0.0F, col_widths_[c] - 8.0F), kTableRowH);
                x += col_widths_[c];
                return r;
            };

            const std::string q_str = t->queue_position > 0U ? std::to_string(t->queue_position) : "*";
            DrawTextBox(canvas, q_str, font_body_, muted_fg, cell_at(0), TextAlign::Left, true);

            const SkRect name_cell = cell_at(1);
            if (name_cell.width() > 18.0F) {
                const SkRect ico_box = SkRect::MakeXYWH(
                    name_cell.left(), ry + (kTableRowH - 14.0F) * 0.5F, 14.0F, 14.0F
                );
                DrawIcon(canvas, StateIcon(t->state), ico_box, primary_fg, 1.7F);
                const SkRect name_txt = SkRect::MakeLTRB(
                    ico_box.right() + 5.0F, ry, name_cell.right(), ry + kTableRowH
                );
                DrawTextBox(canvas, t->name, font_body_, primary_fg, name_txt, TextAlign::Left, true);
                if (font_body_.measureText(t->name.data(), t->name.size(), SkTextEncoding::kUTF8) >
                    name_txt.width()) {
                    AddTooltipZone(name_cell, t->name);
                }
            } else {
                DrawTextBox(canvas, t->name, font_body_, primary_fg, name_cell, TextAlign::Left, true);
            }

            DrawTextBox(
                canvas,
                FormatBytes(t->wanted_bytes > 0 ? t->wanted_bytes : t->total_bytes),
                font_body_,
                secondary_fg,
                cell_at(2),
                TextAlign::Left,
                true
            );
            DrawProgressBar(canvas, cell_at(3), t->progress, accent, font_small_, palette_, true);
            DrawTextBox(
                canvas, TorrentStateText(t->state), font_body_, primary_fg, cell_at(4), TextAlign::Left, true
            );
            DrawTextBox(
                canvas,
                std::to_string(t->connected_seeds),
                font_body_,
                secondary_fg,
                cell_at(5),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                std::to_string(t->connected_peers),
                font_body_,
                secondary_fg,
                cell_at(6),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->download_bps))),
                font_body_,
                primary_fg,
                cell_at(7),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->upload_bps))),
                font_body_,
                secondary_fg,
                cell_at(8),
                TextAlign::Left,
                true
            );
            const std::uint64_t eta = t->eta_seconds > 0 ? static_cast<std::uint64_t>(t->eta_seconds) : 0ULL;
            DrawTextBox(
                canvas, FormatEta(eta), font_body_, secondary_fg, cell_at(9), TextAlign::Left, true
            );

            const double ratio =
                t->verified_bytes > 0
                    ? static_cast<double>(t->uploaded_bytes) / static_cast<double>(t->verified_bytes)
                    : 0.0;
            char ratio_buf[24]{};
            std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f", ratio);
            DrawTextBox(
                canvas, ratio_buf, font_body_, secondary_fg, cell_at(10), TextAlign::Left, true
            );
            DrawTextBox(
                canvas,
                t->category.empty() ? std::string_view("") : std::string_view(t->category),
                font_body_,
                secondary_fg,
                cell_at(11),
                TextAlign::Left,
                true
            );
        }

        if (table_scroll_.MaxScroll() > 0.0F) {
            const UiRect track{body_rect.right() - 8.0F, body_rect.top() + 2.0F, 6.0F, body_rect.height() - 4.0F};
            const UiRect thumb = table_scroll_.ScrollbarThumbRect(track);
            SkPaint tp;
            tp.setColor(ToSkColor(palette_.text_muted));
            canvas->drawRect(ToSkRect(thumb), tp);
        }
        canvas->restore();
    }
}

void HarbourApp::DrawInspector(
    SkCanvas* canvas,
    SkRect area,
    const TorrentSnapshot* selected
) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint frame;
    frame.setStyle(SkPaint::kStroke_Style);
    frame.setStrokeWidth(1.0F);
    frame.setColor(ToSkColor(palette_.border_strong));
    canvas->drawRect(area.makeInset(0.5F, 0.5F), frame);

    const SkRect body = SkRect::MakeLTRB(
        area.left() + 10.0F, area.top() + 8.0F, area.right() - 10.0F, area.bottom() - 8.0F
    );
    if (body.height() <= 16.0F) {
        return;
    }

    if (selected == nullptr) {
        const float mid_y = body.centerY();
        DrawTextBox(
            canvas,
            "No torrent selected",
            font_body_,
            palette_.text_secondary,
            SkRect::MakeXYWH(body.left(), mid_y - 18.0F, body.width(), 18.0F),
            TextAlign::Center,
            true
        );
        DrawTextBox(
            canvas,
            "Select a row above to inspect transfer details, trackers, peers, content, and speed",
            font_small_,
            palette_.text_muted,
            SkRect::MakeXYWH(body.left(), mid_y + 2.0F, body.width(), 18.0F),
            TextAlign::Center,
            true
        );
        return;
    }

    file_checkbox_rects_.clear();
    file_priority_rects_.clear();
    inspector_seq_checkbox_rect_ = SkRect::MakeEmpty();

    if (inspector_tab_ == InspectorTab::General) {
        const float transfer_h = std::min(126.0F, body.height() * 0.54F);
        const SkRect transfer_box = SkRect::MakeXYWH(body.left(), body.top(), body.width(), transfer_h);
        DrawGroupBox(canvas, transfer_box, "Transfer", font_header_, palette_);

        const float col_w = std::max(140.0F, (transfer_box.width() - 28.0F) * 0.333F);
        const float ty = transfer_box.top() + 18.0F;
        auto draw_pair = [&](float px, float py, std::string_view k, std::string_view v, ColorRgba vc) {
            DrawTextBox(canvas, k, font_small_, palette_.text_muted, SkRect::MakeXYWH(px, py, 86.0F, 18.0F));
            DrawTextBox(
                canvas, v, font_small_, vc, SkRect::MakeXYWH(px + 86.0F, py, col_w - 90.0F, 18.0F),
                TextAlign::Left, true
            );
        };

        const double ratio =
            selected->verified_bytes > 0
                ? static_cast<double>(selected->uploaded_bytes) / static_cast<double>(selected->verified_bytes)
                : 0.0;
        char ratio_buf[24]{};
        std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f", ratio);

        const std::uint64_t eta =
            selected->eta_seconds > 0 ? static_cast<std::uint64_t>(selected->eta_seconds) : 0ULL;
        draw_pair(
            transfer_box.left() + 10.0F,
            ty,
            "Downloaded:",
            FormatBytes(selected->verified_bytes) + " / " + FormatBytes(selected->wanted_bytes),
            palette_.text_primary
        );
        draw_pair(
            transfer_box.left() + 10.0F,
            ty + 20.0F,
            "Uploaded:",
            FormatBytes(selected->uploaded_bytes),
            palette_.text_primary
        );

        draw_pair(
            transfer_box.left() + 10.0F + col_w,
            ty,
            "Down Speed:",
            FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, selected->download_bps))),
            palette_.status_downloading
        );
        draw_pair(
            transfer_box.left() + 10.0F + col_w,
            ty + 20.0F,
            "Up Speed:",
            FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, selected->upload_bps))),
            palette_.status_seeding
        );

        draw_pair(
            transfer_box.left() + 10.0F + col_w * 2.0F,
            ty,
            "Share Ratio:",
            ratio_buf,
            palette_.text_primary
        );
        draw_pair(
            transfer_box.left() + 10.0F + col_w * 2.0F,
            ty + 20.0F,
            "ETA:",
            FormatEta(eta),
            palette_.text_secondary
        );

        const float heatmap_y = ty + 44.0F;
        if (transfer_box.bottom() - heatmap_y >= 24.0F) {
            DrawPieceHeatmap(
                canvas,
                SkRect::MakeLTRB(
                    transfer_box.left() + 10.0F,
                    heatmap_y,
                    transfer_box.right() - 10.0F,
                    std::min(transfer_box.bottom() - 8.0F, heatmap_y + 42.0F)
                ),
                selected->have_pieces,
                selected->piece_availability,
                palette_,
                &font_small_
            );
        }

        const SkRect info_box = SkRect::MakeLTRB(
            body.left(), transfer_box.bottom() + 8.0F, body.right(), body.bottom()
        );
        if (info_box.height() >= 44.0F) {
            DrawGroupBox(canvas, info_box, "Information", font_header_, palette_);
            const float iy = info_box.top() + 18.0F;
            const std::string_view fmt_label =
                selected->version == TorrentVersion::Hybrid
                    ? "Hybrid (v1 + v2)"
                    : (selected->version == TorrentVersion::V2 ? "v2" : "v1");
            const float half_w = std::max(180.0F, (info_box.width() - 28.0F) * 0.5F);
            DrawTextBox(
                canvas,
                "Save Path:",
                font_small_,
                palette_.text_muted,
                SkRect::MakeXYWH(info_box.left() + 10.0F, iy, 76.0F, 18.0F)
            );
            DrawTextBox(
                canvas,
                selected->save_path,
                font_small_,
                palette_.text_primary,
                SkRect::MakeXYWH(info_box.left() + 86.0F, iy, half_w - 86.0F, 18.0F),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                "Info Hash:",
                font_small_,
                palette_.text_muted,
                SkRect::MakeXYWH(info_box.left() + 14.0F + half_w, iy, 72.0F, 18.0F)
            );
            DrawTextBox(
                canvas,
                selected->info_hash_hex + " (" + std::string(fmt_label) + ")",
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(info_box.left() + 86.0F + half_w, iy, half_w - 86.0F, 18.0F),
                TextAlign::Left,
                true
            );
            if (info_box.height() >= 68.0F) {
                inspector_seq_checkbox_rect_ =
                    SkRect::MakeXYWH(info_box.left() + 10.0F, iy + 22.0F, 168.0F, 22.0F);
                seq_checkbox_anim_.SetTarget(selected->sequential ? 1.0F : 0.0F);
                DrawCheckbox(
                    canvas,
                    inspector_seq_checkbox_rect_,
                    selected->sequential,
                    "Sequential order",
                    font_body_,
                    palette_,
                    seq_checkbox_anim_.current
                );
                AddTooltipZone(
                    inspector_seq_checkbox_rect_,
                    "Download pieces in sequential order"
                );
                if (!selected->error_message.empty()) {
                    DrawTextBox(
                        canvas,
                        "Error: " + selected->error_message,
                        font_small_,
                        palette_.status_error,
                        SkRect::MakeLTRB(
                            inspector_seq_checkbox_rect_.right() + 12.0F,
                            iy + 24.0F,
                            info_box.right() - 10.0F,
                            iy + 42.0F
                        ),
                        TextAlign::Left,
                        true
                    );
                }
            }
        }
        return;
    }

    if (inspector_tab_ == InspectorTab::Speed) {
        const auto chart_it = torrent_charts_.find(selected->id);
        const SpeedChart& chart =
            chart_it != torrent_charts_.end() ? chart_it->second : empty_chart_;
        chart.Draw(canvas, body, font_small_, palette_);
        return;
    }

    constexpr float kSubHdrH = 22.0F;
    const SkRect sub_hdr = SkRect::MakeXYWH(body.left(), body.top(), body.width(), kSubHdrH);
    SkPaint hdr_bg;
    hdr_bg.setColor(ToSkColor(palette_.bg_elevated));
    canvas->drawRect(sub_hdr, hdr_bg);
    SkPaint hdr_sep;
    hdr_sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(sub_hdr.left(), sub_hdr.bottom(), sub_hdr.right(), sub_hdr.bottom(), hdr_sep);

    const SkRect list_body =
        SkRect::MakeLTRB(body.left(), sub_hdr.bottom() + 2.0F, body.right(), body.bottom());
    if (list_body.height() <= 8.0F) {
        return;
    }

    if (inspector_tab_ == InspectorTab::Trackers) {
        DrawTextBox(canvas, "URL", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.56F, kSubHdrH));
        DrawTextBox(canvas, "Status", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.58F, sub_hdr.top(), sub_hdr.width() * 0.26F, kSubHdrH));
        DrawTextBox(canvas, "Seeds / Peers", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.85F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::HttpSources) {
        DrawTextBox(canvas, "WebSeed URL", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.58F, kSubHdrH));
        DrawTextBox(canvas, "Status", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.60F, sub_hdr.top(), sub_hdr.width() * 0.24F, kSubHdrH));
        DrawTextBox(canvas, "Down Speed", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.85F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::Peers) {
        DrawTextBox(canvas, "IP / Address", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.22F, kSubHdrH));
        DrawTextBox(canvas, "Connection", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.23F, sub_hdr.top(), sub_hdr.width() * 0.10F, kSubHdrH));
        DrawTextBox(canvas, "Client", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.34F, sub_hdr.top(), sub_hdr.width() * 0.24F, kSubHdrH));
        DrawTextBox(canvas, "Down Speed", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.59F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Up Speed", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.74F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Progress", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.89F, sub_hdr.top(), sub_hdr.width() * 0.10F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::Content) {
        DrawTextBox(canvas, "Name", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.52F, kSubHdrH));
        DrawTextBox(canvas, "Total Size", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.54F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Progress", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.70F, sub_hdr.top(), sub_hdr.width() * 0.16F, kSubHdrH));
        DrawTextBox(canvas, "Priority", font_small_, palette_.text_muted, SkRect::MakeXYWH(sub_hdr.right() - 72.0F, sub_hdr.top(), 72.0F, kSubHdrH));
    }

    canvas->save();
    canvas->clipRect(list_body);
    constexpr float kRowH = 24.0F;

    if (inspector_tab_ == InspectorTab::Trackers) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->trackers.size()) * kRowH, list_body.height());
        if (selected->trackers.empty()) {
            DrawTextBox(
                canvas,
                "No trackers configured",
                font_small_,
                palette_.text_muted,
                list_body,
                TextAlign::Center,
                true
            );
        }
        const auto vis = ComputeVisibleRows(
            selected->trackers.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            const auto& tr = selected->trackers[i];
            DrawTextBox(
                canvas,
                tr.url,
                font_body_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.56F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                tr.status,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.58F, y, list_body.width() * 0.26F, kRowH),
                TextAlign::Left,
                true
            );
            const std::string counts =
                std::to_string(tr.seeders) + " / " + std::to_string(tr.leechers);
            DrawTextBox(
                canvas,
                counts,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.85F, y, list_body.width() * 0.14F, kRowH),
                TextAlign::Left,
                true
            );
        }
    } else if (inspector_tab_ == InspectorTab::HttpSources) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->web_seeds.size()) * kRowH, list_body.height());
        if (selected->web_seeds.empty()) {
            DrawTextBox(
                canvas,
                "No HTTP sources / WebSeeds configured",
                font_small_,
                palette_.text_muted,
                list_body,
                TextAlign::Center,
                true
            );
        }
        const auto vis = ComputeVisibleRows(
            selected->web_seeds.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            const auto& ws = selected->web_seeds[i];
            DrawTextBox(
                canvas,
                ws.url,
                font_body_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.58F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                ws.status,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.60F, y, list_body.width() * 0.24F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, ws.download_bps))),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.85F, y, list_body.width() * 0.14F, kRowH),
                TextAlign::Left,
                true
            );
        }
    } else if (inspector_tab_ == InspectorTab::Peers) {
        peer_row_rects_.clear();
        inspector_scroll_.SetBounds(static_cast<float>(selected->peers.size()) * kRowH, list_body.height());
        if (selected->peers.empty()) {
            DrawTextBox(
                canvas,
                "No connected peers",
                font_small_,
                palette_.text_muted,
                list_body,
                TextAlign::Center,
                true
            );
        }
        const auto vis = ComputeVisibleRows(
            selected->peers.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& p = selected->peers[i];
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            peer_row_rects_.push_back(SidebarLabelItem{
                p.address, SkRect::MakeXYWH(list_body.left(), y, list_body.width(), kRowH)
            });
            DrawTextBox(
                canvas,
                p.address,
                font_body_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.22F, kRowH),
                TextAlign::Left,
                true
            );
            std::string_view proto_str = "TCP";
            if (p.transport == TransportKind::Utp) {
                proto_str = "uTP";
            } else if (p.transport == TransportKind::Socks5Tcp) {
                proto_str = "SOCKS5";
            }
            DrawTextBox(
                canvas,
                proto_str,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.23F, y, list_body.width() * 0.10F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                p.client + (p.encrypted ? " (MSE)" : ""),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.34F, y, list_body.width() * 0.24F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.download_bps))),
                font_small_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.59F, y, list_body.width() * 0.14F, kRowH),
                TextAlign::Left,
                true
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.upload_bps))),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.74F, y, list_body.width() * 0.14F, kRowH),
                TextAlign::Left,
                true
            );
            char pct[16]{};
            std::snprintf(pct, sizeof(pct), "%.0f%%", p.progress * 100.0);
            DrawTextBox(
                canvas,
                pct,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.89F, y, list_body.width() * 0.10F, kRowH),
                TextAlign::Left,
                true
            );
        }
    } else if (inspector_tab_ == InspectorTab::Content) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->files.size()) * kRowH, list_body.height());
        if (selected->files.empty()) {
            DrawTextBox(
                canvas,
                "Metadata pending",
                font_small_,
                palette_.text_muted,
                list_body,
                TextAlign::Center,
                true
            );
        }
        file_checkbox_rects_.assign(selected->files.size(), SkRect::MakeEmpty());
        file_priority_rects_.assign(selected->files.size(), SkRect::MakeEmpty());
        if (file_anim_torrent_id_ != selected->id ||
            file_check_anims_.size() != selected->files.size()) {
            file_anim_torrent_id_ = selected->id;
            file_check_anims_.assign(selected->files.size(), AnimatedFloat{});
            for (std::size_t i = 0; i < selected->files.size(); ++i) {
                file_check_anims_[i].Snap(selected->files[i].priority != FilePriority::Skip ? 1.0F : 0.0F);
            }
        }
        const auto vis = ComputeVisibleRows(
            selected->files.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& f = selected->files[i];
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            const SkRect cb = SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.52F, kRowH);
            file_checkbox_rects_[i] = cb;
            const bool file_wanted = (f.priority != FilePriority::Skip);
            file_check_anims_[i].SetTarget(file_wanted ? 1.0F : 0.0F);
            DrawCheckbox(
                canvas,
                cb,
                file_wanted,
                f.relative_path,
                font_body_,
                palette_,
                file_check_anims_[i].current
            );

            DrawTextBox(
                canvas,
                FormatBytes(f.length),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.54F, y, list_body.width() * 0.14F, kRowH),
                TextAlign::Left,
                true
            );

            const double fprog =
                f.length > 0 ? static_cast<double>(f.completed_bytes) / static_cast<double>(f.length) : 1.0;
            DrawProgressBar(
                canvas,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.70F, y, list_body.width() * 0.16F, kRowH),
                fprog,
                palette_.accent_primary,
                font_small_,
                palette_,
                true
            );

            const SkRect pri_rect =
                SkRect::MakeXYWH(list_body.right() - 84.0F, y + 2.0F, 84.0F, kRowH - 4.0F);
            file_priority_rects_[i] = pri_rect;
            DrawDropdownTrigger(
                canvas,
                pri_rect,
                PriorityText(f.priority),
                font_small_,
                palette_,
                pri_rect.contains(mouse_x_, mouse_y_),
                active_dropdown_.open && active_dropdown_.id == 2 &&
                    dropdown_file_torrent_id_ == selected->id && dropdown_file_index_ == i,
                true
            );
            AddTooltipZone(pri_rect, "Select file download priority");
        }
    }
    canvas->restore();
}

void HarbourApp::DrawInspectorTabStrip(SkCanvas* canvas, SkRect area) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_canvas));
    canvas->drawRect(area, bg);

    SkPaint top_line;
    top_line.setColor(ToSkColor(palette_.border_strong));
    canvas->drawLine(area.left(), area.top(), area.right(), area.top(), top_line);

    struct TabDef {
        std::string_view label;
        IconId icon;
        ColorRgba icon_color;
        std::string_view tip;
    };
    const std::array<TabDef, 6> kTabs{{
        {"General", IconId::Info, palette_.icon_blue, "General — Transfer stats, piece map, and info"},
        {"Trackers", IconId::Globe, palette_.icon_blue, "Trackers — Announce URLs and peer counts"},
        {"Peers", IconId::Users, palette_.icon_teal, "Peers — Connected peers and transport"},
        {"HTTP Sources", IconId::Globe, palette_.icon_blue, "HTTP Sources — WebSeeds"},
        {"Content", IconId::FileText, palette_.icon_orange, "Content — File list and priorities"},
        {"Speed", IconId::BarChart, palette_.icon_green, "Speed — Live bandwidth chart"},
    }};

    float lx = area.left();
    for (std::size_t i = 0; i < 5U; ++i) {
        const float w =
            std::ceil(font_body_.measureText(kTabs[i].label.data(), kTabs[i].label.size(), SkTextEncoding::kUTF8)) +
            38.0F;
        inspector_tab_rects_[i] = SkRect::MakeXYWH(lx, area.top(), w, area.height());
        const bool active = inspector_open_ && (static_cast<std::size_t>(inspector_tab_) == i);
        const bool hovered = inspector_tab_rects_[i].contains(mouse_x_, mouse_y_);
        DrawClassicTabButton(
            canvas,
            inspector_tab_rects_[i],
            kTabs[i].label,
            kTabs[i].icon,
            kTabs[i].icon_color,
            font_body_,
            palette_,
            active,
            hovered,
            true
        );
        AddTooltipZone(inspector_tab_rects_[i], std::string(kTabs[i].tip));
        lx += w;
    }

    const float speed_w =
        std::ceil(font_body_.measureText(kTabs[5].label.data(), kTabs[5].label.size(), SkTextEncoding::kUTF8)) +
        38.0F;
    inspector_tab_rects_[5] =
        SkRect::MakeXYWH(area.right() - speed_w, area.top(), speed_w, area.height());
    const bool speed_active = inspector_open_ && (inspector_tab_ == InspectorTab::Speed);
    DrawClassicTabButton(
        canvas,
        inspector_tab_rects_[5],
        kTabs[5].label,
        kTabs[5].icon,
        kTabs[5].icon_color,
        font_body_,
        palette_,
        speed_active,
        inspector_tab_rects_[5].contains(mouse_x_, mouse_y_),
        true
    );
    AddTooltipZone(inspector_tab_rects_[5], std::string(kTabs[5].tip));
}

void HarbourApp::DrawStatusBar(SkCanvas* canvas, SkRect area, const SessionSnapshot& snap) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.left(), area.top(), area.right(), area.top(), sep);

    const float y = area.top();
    const float h = area.height();
    float rx = area.right() - 8.0F;

    auto draw_right_metric = [&](std::string_view text, IconId icon, ColorRgba icon_col, std::string_view tip) {
        const float tw = font_small_.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
        const float box_w = tw + 22.0F;
        rx -= box_w;
        const SkRect metric_r = SkRect::MakeXYWH(rx, y, box_w, h);
        const SkRect ico = SkRect::MakeXYWH(rx + 2.0F, y + (h - 12.0F) * 0.5F, 12.0F, 12.0F);
        DrawIcon(canvas, icon, ico, icon_col, 1.7F);
        DrawTextBox(
            canvas,
            text,
            font_small_,
            palette_.text_secondary,
            SkRect::MakeXYWH(rx + 18.0F, y, tw + 4.0F, h),
            TextAlign::Left,
            true
        );
        AddTooltipZone(metric_r, std::string(tip));
        canvas->drawLine(rx - 4.0F, y + 4.0F, rx - 4.0F, y + h - 4.0F, sep);
        rx -= 10.0F;
    };

    std::uint64_t sum_down = 0;
    std::uint64_t sum_up = 0;
    for (const auto& t : snap.torrents) {
        sum_down += t.verified_bytes;
        sum_up += t.uploaded_bytes;
    }

    const std::string up_str =
        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, snap.total_upload_bps))) + " (" +
        FormatBytes(sum_up) + ")";
    draw_right_metric(up_str, IconId::ArrowUp, palette_.icon_blue, "Global upload speed (session total)");

    const std::string down_str =
        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, snap.total_download_bps))) + " (" +
        FormatBytes(sum_down) + ")";
    draw_right_metric(down_str, IconId::ArrowDown, palette_.icon_green, "Global download speed (session total)");

    status_alt_btn_rect_ = SkRect::MakeXYWH(rx - 26.0F, y + 2.0F, 24.0F, h - 4.0F);
    DrawIconButton(
        canvas,
        status_alt_btn_rect_,
        IconId::SpeedLimit,
        palette_,
        status_alt_btn_rect_.contains(mouse_x_, mouse_y_),
        snap.alt_speed_active,
        true,
        false,
        -1.0F,
        snap.alt_speed_active ? palette_.icon_orange : palette_.icon_teal
    );
    AddTooltipZone(
        status_alt_btn_rect_,
        snap.alt_speed_active ? "Alternative speed limits enabled (click to disable)"
                              : "Alternative speed limits disabled (click to enable)"
    );
    rx -= 32.0F;
    canvas->drawLine(rx, y + 4.0F, rx, y + h - 4.0F, sep);
    rx -= 8.0F;

    const ColorRgba conn_col = snap.proxy_active ? palette_.icon_orange : palette_.icon_green;
    const std::string_view conn_str =
        snap.proxy_active ? "Proxy Active" : "Direct";
    draw_right_metric(
        conn_str,
        IconId::Globe,
        conn_col,
        snap.proxy_active ? "Connections routed via SOCKS5 proxy" : "Direct peer connections"
    );

    const std::string dht_str = "DHT: " + std::to_string(snap.dht_nodes) + " nodes";
    draw_right_metric(dht_str, IconId::Activity, palette_.icon_blue, "Connected DHT routing table nodes");
}

void HarbourApp::AddTooltipZone(SkRect rect, std::string text) {
    if (!rect.isEmpty() && !text.empty()) {
        tooltip_zones_.push_back(TooltipZone{
            UiRect{rect.left(), rect.top(), rect.width(), rect.height()},
            std::move(text)
        });
    }
}

void HarbourApp::OpenMenuDropdown(std::size_t menu_idx) {
    if (menu_idx >= menu_item_rects_.size()) {
        return;
    }
    open_menu_idx_ = menu_idx;
    const SkRect& anchor = menu_item_rects_[menu_idx];
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_.clear();
    if (menu_idx == 0) {
        context_menu_items_ = {
            ContextMenuItem::Action("Add Torrent File...", 500, IconId::FilePlus),
            ContextMenuItem::Action("Add Torrent Link...", 501, IconId::Magnet),
            ContextMenuItem::Action("Create Torrent...", 502, IconId::Plus),
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("Exit", 503, IconId::PauseCircle)
        };
    } else if (menu_idx == 1) {
        context_menu_items_ = {
            ContextMenuItem::Action("Resume", 1, IconId::Play),
            ContextMenuItem::Action("Pause", 2, IconId::Pause),
            ContextMenuItem::Action("Force Recheck", 3, IconId::Refresh),
            ContextMenuItem::Action("Force Reannounce", 4, IconId::Activity),
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("Remove...", 10, IconId::Trash),
            ContextMenuItem::Action("Remove + Delete Data...", 11, IconId::Trash, true)
        };
    } else if (menu_idx == 2) {
        context_menu_items_ = {
            ContextMenuItem::Check("Show Left Sidebar", 510, sidebar_visible_),
            ContextMenuItem::Check("Show Bottom Inspector", 511, inspector_open_),
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("Settings...", 520, IconId::Settings)
        };
    } else if (menu_idx == 3) {
        context_menu_items_ = {
            ContextMenuItem::Action("Create Torrent...", 502, IconId::Plus),
            ContextMenuItem::Action("Options...", 520, IconId::Settings)
        };
    } else {
        context_menu_items_ = {
            ContextMenuItem::Action("About Harbour", 530, IconId::Info)
        };
    }

    LayoutContextMenu(
        context_menu_items_, context_menu_rect_, anchor.left(), anchor.bottom(), logical_w, logical_h, font_body_, 210.0F
    );
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OnMouseMove(float phys_x, float phys_y) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    mouse_x_ = phys_x / dpi;
    mouse_y_ = phys_y / dpi;

    if (resizing_col_.has_value()) {
        std::array<float, kTableColumnCount> current{};
        for (std::size_t i = 0; i < kTableColumnCount && i < col_widths_.size(); ++i) {
            current[i] = col_widths_[i];
        }
        const float delta = mouse_x_ - resize_start_x_;
        ResizeTableColumn(
            custom_col_widths_,
            current,
            *resizing_col_,
            resize_start_width_ + delta,
            std::max(0.0F, table_rect_.width() - 8.0F)
        );
        window_.SetCursorShape(CursorShape::SizeWE);
        window_.RequestRedraw();
        return;
    }

    if (split_.dragging) {
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        split_.UpdateDrag(
            mouse_y_,
            logical_h - statusbar_rect_.height() - inspector_tab_strip_rect_.height()
        );
        RebuildLayout();
    }

    if (context_menu_open_ && open_menu_idx_.has_value()) {
        for (std::size_t i = 0; i < menu_item_rects_.size(); ++i) {
            if (menu_item_rects_[i].contains(mouse_x_, mouse_y_) && i != *open_menu_idx_) {
                OpenMenuDropdown(i);
                break;
            }
        }
    }

    UpdateMainCursor();

    std::optional<TooltipZone> next_tip;
    if (!context_menu_open_ && !active_dropdown_.open) {
        for (auto it = tooltip_zones_.rbegin(); it != tooltip_zones_.rend(); ++it) {
            if (it->rect.Contains(mouse_x_, mouse_y_)) {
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
        if (hovered_tooltip_.has_value()) {
            tooltip_hover_since_ = std::chrono::steady_clock::now();
            window_.ScheduleHoverTimer(410);
        } else {
            window_.CancelHoverTimer();
        }
    }
    window_.RequestRedraw();
}

void HarbourApp::UpdateMainCursor() {
    if (split_.dragging || split_rect_.contains(mouse_x_, mouse_y_)) {
        window_.SetCursorShape(CursorShape::SizeNS);
        return;
    }
    if (resizing_col_.has_value() ||
        (table_rect_.contains(mouse_x_, mouse_y_) &&
         mouse_y_ < table_rect_.top() + kTableHeaderH &&
         HitTestColumnDivider(mouse_x_ - (table_rect_.left() + 4.0F), col_widths_).has_value())) {
        window_.SetCursorShape(CursorShape::SizeWE);
        return;
    }
    if (context_menu_open_) {
        for (const auto& item : context_menu_items_) {
            if (!item.is_separator && item.rect.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        for (const auto& mr : menu_item_rects_) {
            if (mr.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        window_.SetCursorShape(CursorShape::Arrow);
        return;
    }
    if (active_dropdown_.open) {
        if (active_dropdown_.HitTestItem(mouse_x_, mouse_y_).has_value() ||
            active_dropdown_.trigger_rect.Contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
        window_.SetCursorShape(CursorShape::Arrow);
        return;
    }
    if (search_rect_.contains(mouse_x_, mouse_y_)) {
        window_.SetCursorShape(CursorShape::IBeam);
        return;
    }
    for (const auto& mr : menu_item_rects_) {
        if (mr.contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
    }
    for (const auto& btn : toolbar_buttons_) {
        if (btn.enabled && btn.rect.contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
    }
    if (filter_by_btn_rect_.contains(mouse_x_, mouse_y_) ||
        status_alt_btn_rect_.contains(mouse_x_, mouse_y_)) {
        window_.SetCursorShape(CursorShape::Hand);
        return;
    }
    for (const auto& tr : inspector_tab_rects_) {
        if (tr.contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
    }
    if (sidebar_visible_ && sidebar_rect_.contains(mouse_x_, mouse_y_)) {
        if (sec_status_hdr_.contains(mouse_x_, mouse_y_) ||
            sec_cats_hdr_.contains(mouse_x_, mouse_y_) ||
            sec_tags_hdr_.contains(mouse_x_, mouse_y_) ||
            sec_trackers_hdr_.contains(mouse_x_, mouse_y_) ||
            sidebar_add_cat_btn_.contains(mouse_x_, mouse_y_) ||
            sidebar_add_tag_btn_.contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
        for (const auto& r : sidebar_item_rects_) {
            if (r.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        for (const auto& it : sidebar_cat_rects_) {
            if (it.rect.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        for (const auto& it : sidebar_tag_rects_) {
            if (it.rect.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        for (const auto& it : sidebar_tracker_rects_) {
            if (it.rect.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
    }
    if (table_rect_.contains(mouse_x_, mouse_y_) && mouse_y_ < table_rect_.top() + kTableHeaderH) {
        window_.SetCursorShape(CursorShape::Hand);
        return;
    }
    if (inspector_open_ && inspector_rect_.contains(mouse_x_, mouse_y_)) {
        if (inspector_tab_ == InspectorTab::General &&
            inspector_seq_checkbox_rect_.contains(mouse_x_, mouse_y_)) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
        if (inspector_tab_ == InspectorTab::Content) {
            for (const auto& r : file_checkbox_rects_) {
                if (r.contains(mouse_x_, mouse_y_)) {
                    window_.SetCursorShape(CursorShape::Hand);
                    return;
                }
            }
            for (const auto& r : file_priority_rects_) {
                if (r.contains(mouse_x_, mouse_y_)) {
                    window_.SetCursorShape(CursorShape::Hand);
                    return;
                }
            }
        }
    }
    window_.SetCursorShape(CursorShape::Arrow);
}

void HarbourApp::OnMouseButton(
    MouseButton btn,
    bool down,
    float phys_x,
    float phys_y,
    bool ctrl,
    bool shift
) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float x = phys_x / dpi;
    const float y = phys_y / dpi;
    mouse_x_ = x;
    mouse_y_ = y;

    if (!down) {
        if (resizing_col_.has_value()) {
            resizing_col_.reset();
            window_.SetCursorShape(CursorShape::Arrow);
            window_.RequestRedraw();
        }
        if (split_.dragging) {
            split_.EndDrag();
            window_.SetCursorShape(CursorShape::Arrow);
            window_.RequestRedraw();
        }
        return;
    }

    if (btn == MouseButton::Left && menubar_rect_.contains(x, y)) {
        for (std::size_t i = 0; i < menu_item_rects_.size(); ++i) {
            if (menu_item_rects_[i].contains(x, y)) {
                active_dropdown_.Close();
                if (context_menu_open_ && open_menu_idx_.has_value() && *open_menu_idx_ == i) {
                    context_menu_open_ = false;
                    open_menu_idx_.reset();
                } else {
                    OpenMenuDropdown(i);
                }
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Left && filter_by_btn_rect_.contains(x, y)) {
        context_menu_open_ = false;
        open_menu_idx_.reset();
        if (active_dropdown_.open && active_dropdown_.id == 1) {
            active_dropdown_.Close();
        } else {
            const float logical_w = static_cast<float>(backend_.Width()) / dpi;
            const float logical_h = static_cast<float>(backend_.Height()) / dpi;
            active_dropdown_.id = 1;
            active_dropdown_.selected_index = static_cast<std::size_t>(filter_by_);
            active_dropdown_.options = {"Name", "Category", "Tracker", "Save Path"};
            LayoutDropdownPopup(
                active_dropdown_,
                UiRect{
                    filter_by_btn_rect_.left(),
                    filter_by_btn_rect_.top(),
                    filter_by_btn_rect_.width(),
                    filter_by_btn_rect_.height()
                },
                logical_w,
                logical_h,
                24.0F,
                110.0F
            );
        }
        window_.RequestRedraw();
        return;
    }

    if (active_dropdown_.open) {
        if (btn == MouseButton::Left) {
            if (const auto hit = active_dropdown_.HitTestItem(x, y)) {
                if (active_dropdown_.id == 1) {
                    filter_by_ = static_cast<SearchFilterBy>(*hit);
                    table_scroll_.offset_y = 0.0F;
                } else if (active_dropdown_.id == 2 && session_ && snapshot_ &&
                           dropdown_file_torrent_id_.has_value()) {
                    const TorrentId tid = *dropdown_file_torrent_id_;
                    for (const auto& t : snapshot_->torrents) {
                        if (t.id == tid && dropdown_file_index_ < t.files.size()) {
                            std::vector<FilePriority> updated;
                            updated.reserve(t.files.size());
                            for (const auto& f : t.files) {
                                updated.push_back(f.priority);
                            }
                            static constexpr std::array<FilePriority, 4> kPrios{
                                FilePriority::Skip,
                                FilePriority::Normal,
                                FilePriority::High,
                                FilePriority::Low
                            };
                            if (*hit < kPrios.size()) {
                                updated[dropdown_file_index_] = kPrios[*hit];
                                session_->SetFilePriorities(tid, std::move(updated));
                            }
                            break;
                        }
                    }
                }
                active_dropdown_.Close();
                window_.RequestRedraw();
                return;
            }
        }
        active_dropdown_.Close();
        window_.RequestRedraw();
        if (btn == MouseButton::Left) {
            return;
        }
    }

    if (context_menu_open_) {
        for (auto& item : context_menu_items_) {
            if (!item.is_separator && item.rect.contains(x, y)) {
                ExecuteContextAction(item.action);
                if (item.action >= 100 && item.action <= 111 && item.action != 101) {
                    item.checked = visible_cols_[static_cast<std::size_t>(item.action - 100)];
                    item.check_anim.SetTarget(item.checked ? 1.0F : 0.0F);
                } else {
                    context_menu_open_ = false;
                    open_menu_idx_.reset();
                }
                window_.RequestRedraw();
                return;
            }
        }
        context_menu_open_ = false;
        open_menu_idx_.reset();
        window_.RequestRedraw();
        if (btn == MouseButton::Left) {
            return;
        }
    }

    if (btn == MouseButton::Left && inspector_open_ && split_rect_.contains(x, y)) {
        split_.BeginDrag(y);
        return;
    }

    if (btn == MouseButton::Left) {

        if (search_rect_.contains(x, y)) {
            search_input_.Focus();
            ResetCursorBlink();
            window_.RequestRedraw();
            return;
        }
        search_input_.Blur();

        for (std::size_t i = 0; i < toolbar_buttons_.size(); ++i) {
            if (toolbar_buttons_[i].rect.contains(x, y) && toolbar_buttons_[i].enabled) {
                if (i == 0) {
                    const std::string clip = Win32Window::GetClipboardText(window_.Hwnd());
                    const std::string prefill = clip.starts_with("magnet:") ? clip : std::string{};
                    OpenMagnetWindow(prefill);
                } else if (i == 1) {
                    if (auto path = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
                        OpenTorrentFromPath(*path);
                    }
                } else if (i == 2) {
                    OpenRemoveWindow(false);
                } else if (i == 3) {
                    ResumeSelected();
                } else if (i == 4) {
                    PauseSelected();
                } else if (i == 5 && session_) {
                    for (TorrentId id : selected_ids_) {
                        session_->MoveTorrentQueue(id, QueueMove::Up);
                    }
                } else if (i == 6 && session_) {
                    for (TorrentId id : selected_ids_) {
                        session_->MoveTorrentQueue(id, QueueMove::Down);
                    }
                } else if (i == 7) {
                    OpenSettingsWindow();
                } else if (i == 8) {
                    OpenCreateTorrentWindow();
                }
                window_.RequestRedraw();
                return;
            }
        }

        if (status_alt_btn_rect_.contains(x, y) && session_) {
            const bool cur_alt = snapshot_ && snapshot_->alt_speed_active;
            session_->SetAltSpeedEnabled(!cur_alt);
            window_.RequestRedraw();
            return;
        }

        if (inspector_tab_strip_rect_.contains(x, y)) {
            for (std::size_t i = 0; i < inspector_tab_rects_.size(); ++i) {
                if (inspector_tab_rects_[i].contains(x, y)) {
                    const auto clicked = static_cast<InspectorTab>(i);
                    if (inspector_open_ && inspector_tab_ == clicked) {
                        inspector_open_ = false;
                    } else {
                        inspector_open_ = true;
                        inspector_tab_ = clicked;
                    }
                    inspector_scroll_.offset_y = 0.0F;
                    RebuildLayout();
                    window_.RequestRedraw();
                    return;
                }
            }
        }

        if (sidebar_visible_ && sidebar_rect_.contains(x, y)) {
            if (sec_status_hdr_.contains(x, y)) {
                sec_status_open_ = !sec_status_open_;
                window_.RequestRedraw();
                return;
            }
            if (sidebar_add_cat_btn_.contains(x, y)) {
                OpenLabelWindow(true);
                return;
            }
            if (sec_cats_hdr_.contains(x, y)) {
                sec_cats_open_ = !sec_cats_open_;
                window_.RequestRedraw();
                return;
            }
            if (sidebar_add_tag_btn_.contains(x, y)) {
                OpenLabelWindow(false);
                return;
            }
            if (sec_tags_hdr_.contains(x, y)) {
                sec_tags_open_ = !sec_tags_open_;
                window_.RequestRedraw();
                return;
            }
            if (sec_trackers_hdr_.contains(x, y)) {
                sec_trackers_open_ = !sec_trackers_open_;
                window_.RequestRedraw();
                return;
            }
            for (std::size_t i = 0; i < sidebar_item_rects_.size(); ++i) {
                if (sidebar_item_rects_[i].contains(x, y)) {
                    active_filter_ = static_cast<SidebarFilter>(i);
                    active_category_.clear();
                    active_tag_.clear();
                    active_tracker_.clear();
                    table_scroll_.offset_y = 0.0F;
                    window_.RequestRedraw();
                    return;
                }
            }
            for (const auto& item : sidebar_cat_rects_) {
                if (item.rect.contains(x, y)) {
                    active_category_.clear();
                    active_tag_.clear();
                    active_tracker_.clear();
                    if (item.name == "__all__") {
                        active_filter_ = SidebarFilter::All;
                    } else if (item.name == "__uncat__") {
                        active_filter_ = SidebarFilter::Uncategorized;
                    } else {
                        active_filter_ = SidebarFilter::Category;
                        active_category_ = item.name;
                    }
                    table_scroll_.offset_y = 0.0F;
                    window_.RequestRedraw();
                    return;
                }
            }
            for (const auto& item : sidebar_tag_rects_) {
                if (item.rect.contains(x, y)) {
                    active_category_.clear();
                    active_tag_.clear();
                    active_tracker_.clear();
                    if (item.name == "__all__") {
                        active_filter_ = SidebarFilter::All;
                    } else if (item.name == "__untagged__") {
                        active_filter_ = SidebarFilter::Untagged;
                    } else {
                        active_filter_ = SidebarFilter::Tag;
                        active_tag_ = item.name;
                    }
                    table_scroll_.offset_y = 0.0F;
                    window_.RequestRedraw();
                    return;
                }
            }
            for (const auto& item : sidebar_tracker_rects_) {
                if (item.rect.contains(x, y)) {
                    active_category_.clear();
                    active_tag_.clear();
                    active_tracker_.clear();
                    if (item.name == "__all__") {
                        active_filter_ = SidebarFilter::All;
                    } else if (item.name == "__trackerless__") {
                        active_filter_ = SidebarFilter::Trackerless;
                    } else if (item.name == "__error__") {
                        active_filter_ = SidebarFilter::TrackerError;
                    } else {
                        active_filter_ = SidebarFilter::TrackerHost;
                        active_tracker_ = item.name;
                    }
                    table_scroll_.offset_y = 0.0F;
                    window_.RequestRedraw();
                    return;
                }
            }
        }
    }

    const SessionSnapshot empty_snap;
    const SessionSnapshot& snap = snapshot_ ? *snapshot_ : empty_snap;
    const auto rows = FilteredAndSortedRows(snap);

    if (table_rect_.contains(x, y)) {
        if (y < table_rect_.top() + kTableHeaderH) {
            if (btn == MouseButton::Right) {
                OpenHeaderColumnMenu(x, y);
                window_.RequestRedraw();
                return;
            }
            if (btn == MouseButton::Left) {
                const float local_x = x - (table_rect_.left() + 4.0F);
                if (auto div_col = HitTestColumnDivider(local_x, col_widths_)) {
                    const auto now = std::chrono::steady_clock::now();
                    const bool is_double =
                        last_divider_click_time_.has_value() &&
                        last_divider_click_col_ == div_col &&
                        (now - *last_divider_click_time_) <= std::chrono::milliseconds(400);
                    last_divider_click_time_ = now;
                    last_divider_click_col_ = div_col;
                    if (is_double) {
                        custom_col_widths_.fill(0.0F);
                        resizing_col_.reset();
                    } else {
                        resizing_col_ = *div_col;
                        resize_start_x_ = x;
                        resize_start_width_ = col_widths_[*div_col];
                        window_.SetCursorShape(CursorShape::SizeWE);
                    }
                    window_.RequestRedraw();
                    return;
                }
                if (auto col = HitTestColumnHeader(local_x, col_widths_)) {
                    if (sort_column_ == *col) {
                        sort_ascending_ = !sort_ascending_;
                    } else {
                        sort_column_ = *col;
                        sort_ascending_ = true;
                    }
                }
                window_.RequestRedraw();
                return;
            }
        }

        const float rel_y = y - (table_rect_.top() + kTableHeaderH) + table_scroll_.offset_y;
        const auto row_idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kTableRowH);
        if (row_idx < rows.size()) {
            const TorrentId tid = rows[row_idx]->id;
            if (btn == MouseButton::Right) {
                if (!selected_ids_.contains(tid)) {
                    selected_ids_.clear();
                    selected_ids_.insert(tid);
                    last_anchor_id_ = tid;
                }
                OpenRowContextMenu(x, y);
            } else if (btn == MouseButton::Left) {
                if (ctrl) {
                    if (selected_ids_.contains(tid)) {
                        selected_ids_.erase(tid);
                    } else {
                        selected_ids_.insert(tid);
                    }
                    last_anchor_id_ = tid;
                } else if (shift && last_anchor_id_.has_value()) {
                    std::size_t a_idx = row_idx;
                    for (std::size_t j = 0; j < rows.size(); ++j) {
                        if (rows[j]->id == *last_anchor_id_) {
                            a_idx = j;
                            break;
                        }
                    }
                    selected_ids_.clear();
                    const auto [lo, hi] = std::minmax(a_idx, row_idx);
                    for (std::size_t j = lo; j <= hi; ++j) {
                        selected_ids_.insert(rows[j]->id);
                    }
                } else {
                    const auto now = std::chrono::steady_clock::now();
                    const bool is_double = last_click_time_.has_value() && last_click_id_ == tid &&
                        (now - *last_click_time_) <= std::chrono::milliseconds(400);
                    selected_ids_.clear();
                    selected_ids_.insert(tid);
                    last_anchor_id_ = tid;
                    last_click_id_ = tid;
                    last_click_time_ = now;
                    if (is_double) {
                        if (rows[row_idx]->state == TorrentState::Paused) {
                            session_->ResumeTorrent(tid);
                        } else {
                            session_->PauseTorrent(tid);
                        }
                    }
                }
            }
        } else if (!ctrl && !shift && btn == MouseButton::Left) {
            selected_ids_.clear();
        }
        window_.RequestRedraw();
        return;
    }

    if (btn == MouseButton::Right && sidebar_rect_.contains(x, y) && session_) {
        for (const auto& item : sidebar_cat_rects_) {
            if (item.rect.contains(x, y)) {
                if (active_filter_ == SidebarFilter::Category && active_category_ == item.name) {
                    active_filter_ = SidebarFilter::All;
                    active_category_.clear();
                }
                session_->RemoveCategory(item.name);
                window_.RequestRedraw();
                return;
            }
        }
        for (const auto& item : sidebar_tag_rects_) {
            if (item.rect.contains(x, y)) {
                if (active_filter_ == SidebarFilter::Tag && active_tag_ == item.name) {
                    active_filter_ = SidebarFilter::All;
                    active_tag_.clear();
                }
                session_->RemoveGlobalTag(item.name);
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Right && inspector_rect_.contains(x, y) &&
        inspector_tab_ == InspectorTab::Peers) {
        for (const auto& pr : peer_row_rects_) {
            if (pr.rect.contains(x, y)) {
                context_peer_address_ = pr.name;
                std::string ip_only = pr.name;
                if (const std::size_t c = ip_only.rfind(':'); c != std::string::npos) {
                    ip_only = ip_only.substr(0, c);
                }
                const float dpi = std::max(1.0F, window_.DpiScale());
                const float logical_w = static_cast<float>(backend_.Width()) / dpi;
                const float logical_h = static_cast<float>(backend_.Height()) / dpi;
                context_menu_items_ = {
                    ContextMenuItem::Action("Ban Peer (" + ip_only + ")", 400, IconId::AlertTriangle, true),
                    ContextMenuItem::Action("Copy Peer Address", 401, IconId::Copy)
                };
                LayoutContextMenu(
                    context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h, font_body_, 210.0F
                );
                context_menu_open_ = true;
                context_menu_reveal_.Snap(0.0F);
                context_menu_reveal_.SetTarget(1.0F);
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Left && inspector_rect_.contains(x, y)) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(snap); sel != nullptr) {
            if (inspector_tab_ == InspectorTab::General &&
                inspector_seq_checkbox_rect_.contains(x, y)) {
                session_->SetSequential(sel->id, !sel->sequential);
                window_.RequestRedraw();
                return;
            }
            if (inspector_tab_ == InspectorTab::Content) {
                for (std::size_t i = 0; i < sel->files.size(); ++i) {
                    std::vector<FilePriority> updated;
                    updated.reserve(sel->files.size());
                    for (const auto& f : sel->files) {
                        updated.push_back(f.priority);
                    }
                    if (i < file_checkbox_rects_.size() && file_checkbox_rects_[i].contains(x, y)) {
                        updated[i] =
                            updated[i] == FilePriority::Skip ? FilePriority::Normal : FilePriority::Skip;
                        session_->SetFilePriorities(sel->id, std::move(updated));
                        window_.RequestRedraw();
                        return;
                    }
                    if (i < file_priority_rects_.size() && file_priority_rects_[i].contains(x, y)) {
                        const float logical_w = static_cast<float>(backend_.Width()) / dpi;
                        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
                        std::size_t sel_idx = 1;
                        if (updated[i] == FilePriority::Skip) sel_idx = 0;
                        else if (updated[i] == FilePriority::Normal) sel_idx = 1;
                        else if (updated[i] == FilePriority::High) sel_idx = 2;
                        else if (updated[i] == FilePriority::Low) sel_idx = 3;
                        dropdown_file_torrent_id_ = sel->id;
                        dropdown_file_index_ = i;
                        active_dropdown_.id = 2;
                        active_dropdown_.selected_index = sel_idx;
                        active_dropdown_.options = {"Skip", "Normal", "High", "Low"};
                        LayoutDropdownPopup(
                            active_dropdown_,
                            UiRect{
                                file_priority_rects_[i].left(),
                                file_priority_rects_[i].top(),
                                file_priority_rects_[i].width(),
                                file_priority_rects_[i].height()
                            },
                            logical_w,
                            logical_h,
                            24.0F,
                            84.0F
                        );
                        window_.RequestRedraw();
                        return;
                    }
                }
            }
        }
    }
}

void HarbourApp::OnMouseWheel(float delta_y, float phys_x, float phys_y, bool) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    mouse_x_ = phys_x / dpi;
    mouse_y_ = phys_y / dpi;

    if (table_rect_.contains(mouse_x_, mouse_y_)) {
        table_scroll_.SmoothScrollBy(-delta_y * 48.0F, animations_enabled_);
    } else if (sidebar_visible_ && sidebar_rect_.contains(mouse_x_, mouse_y_)) {
        sidebar_scroll_.SmoothScrollBy(-delta_y * 42.0F, animations_enabled_);
    } else if (inspector_open_ && inspector_rect_.contains(mouse_x_, mouse_y_)) {
        inspector_scroll_.SmoothScrollBy(-delta_y * 42.0F, animations_enabled_);
    }
    window_.RequestRedraw();
}

void HarbourApp::OnKey(std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
    if (!down) {
        return;
    }
    auto get_clip = [this]() { return Win32Window::GetClipboardText(window_.Hwnd()); };

    if (vk == VK_ESCAPE) {
        context_menu_open_ = false;
        open_menu_idx_.reset();
        active_dropdown_.Close();
        search_input_.Blur();
    } else if (ctrl && vk == 'O') {
        if (auto p = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
            OpenTorrentFromPath(*p);
        }
    } else if (ctrl && vk == 'F') {
        search_input_.Focus(true);
        ResetCursorBlink();
    } else if (ctrl && vk == 'M') {
        OpenMagnetWindow();
    } else if (ctrl && vk == 'N') {
        OpenCreateTorrentWindow();
    } else if (search_input_.focused) {
        ResetCursorBlink();
        if (ctrl && vk == 'V') {
            search_input_.InsertText(get_clip());
        } else if (ctrl && vk == 'A') {
            search_input_.SelectAll();
        } else if (vk == VK_BACK) {
            search_input_.Backspace();
        } else if (vk == VK_DELETE) {
            search_input_.DeleteForward();
        } else if (vk == VK_LEFT) {
            search_input_.MoveLeft(shift);
        } else if (vk == VK_RIGHT) {
            search_input_.MoveRight(shift);
        }
    } else if (vk == VK_DELETE && !selected_ids_.empty()) {
        OpenRemoveWindow(shift);
    } else if (ctrl && vk == 'A' && snapshot_) {
        const auto rows = FilteredAndSortedRows(*snapshot_);
        selected_ids_.clear();
        for (const auto* r : rows) {
            selected_ids_.insert(r->id);
        }
        if (!rows.empty()) {
            last_anchor_id_ = rows.front()->id;
        }
    } else if ((vk == VK_UP || vk == VK_DOWN) && snapshot_) {
        const auto rows = FilteredAndSortedRows(*snapshot_);
        if (!rows.empty()) {
            std::size_t cur_idx = 0;
            bool has_cur = false;
            if (last_anchor_id_.has_value()) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (rows[i]->id == *last_anchor_id_) {
                        cur_idx = i;
                        has_cur = true;
                        break;
                    }
                }
            }
            if (!has_cur && !selected_ids_.empty()) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (selected_ids_.contains(rows[i]->id)) {
                        cur_idx = i;
                        has_cur = true;
                        break;
                    }
                }
            }
            std::size_t next_idx = cur_idx;
            if (!has_cur) {
                next_idx = (vk == VK_UP) ? (rows.size() - 1U) : 0U;
            } else if (vk == VK_UP && cur_idx > 0U) {
                next_idx = cur_idx - 1U;
            } else if (vk == VK_DOWN && cur_idx + 1U < rows.size()) {
                next_idx = cur_idx + 1U;
            }
            if (shift && has_cur) {
                const auto [lo, hi] = std::minmax(cur_idx, next_idx);
                for (std::size_t i = lo; i <= hi; ++i) {
                    selected_ids_.insert(rows[i]->id);
                }
            } else {
                selected_ids_.clear();
                selected_ids_.insert(rows[next_idx]->id);
            }
            last_anchor_id_ = rows[next_idx]->id;
            ScrollTableRowIntoView(next_idx);
        }
    } else if (vk == VK_SPACE && !selected_ids_.empty() && snapshot_ && session_) {
        bool any_active = false;
        for (const auto& t : snapshot_->torrents) {
            if (selected_ids_.contains(t.id) && t.state != TorrentState::Paused) {
                any_active = true;
                break;
            }
        }
        if (any_active) {
            PauseSelected();
        } else {
            ResumeSelected();
        }
    } else if (vk == VK_RETURN && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            ShellExecuteW(
                window_.Hwnd(), L"open", ToWide(sel->save_path).c_str(), nullptr, nullptr, SW_SHOWNORMAL
            );
        }
    }
    window_.RequestRedraw();
}

void HarbourApp::OnChar(std::uint32_t codepoint) {
    if (search_input_.focused) {
        search_input_.InsertChar(codepoint);
        ResetCursorBlink();
        window_.RequestRedraw();
    }
}

void HarbourApp::OnDropFiles(std::vector<std::filesystem::path> paths) {
    for (const auto& p : paths) {
        if (p.extension() == ".torrent") {
            OpenTorrentFromPath(p);
            break;
        }
    }
    window_.ShowAndRestore();
    window_.RequestRedraw();
}

void HarbourApp::OnTrayCommand(std::uint32_t command_id) {
    if (!session_) {
        return;
    }
    if (command_id == kTrayCmdPauseAll && snapshot_) {
        for (const auto& t : snapshot_->torrents) {
            session_->PauseTorrent(t.id);
        }
    } else if (command_id == kTrayCmdResumeAll && snapshot_) {
        for (const auto& t : snapshot_->torrents) {
            session_->ResumeTorrent(t.id);
        }
    } else if (command_id == kTrayCmdExit) {
        allow_background_quit_ = true;
        window_.RequestQuit();
    }
}

void HarbourApp::OpenTorrentFromPath(const std::filesystem::path& path) {
    if (!session_) {
        return;
    }
    auto file = NativeFile::OpenReadOnly(path);
    if (!file) {
        return;
    }
    auto sz = file->Size();
    if (!sz || *sz == 0 || *sz > (32ULL * 1024ULL * 1024ULL)) {
        return;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(*sz));
    auto rd = file->ReadAt(0, bytes);
    if (!rd || *rd != bytes.size()) {
        return;
    }
    auto meta = ParseTorrentBytes(bytes);
    if (!meta) {
        return;
    }
    CloseSecondaryHost(add_host_);
    const auto cur_cfg = session_->CurrentSettings();
    add_dialog_.OpenTorrent(path, std::move(*meta), cur_cfg.download_dir, cur_cfg.categories);
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && add_host_.active) {
            add_host_.backend.Resize(w, h);
            RenderAddWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (add_host_.active) {
            add_host_.backend.Resize(
                add_host_.window.ClientWidth(), add_host_.window.ClientHeight()
            );
            RenderAddWindow();
        }
    };
    cb.on_paint = [this]() { RenderAddWindow(); };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = add_dialog_.StepAnimation(dt, animations_enabled_);
        add_host_.window.SetAnimationActive(active);
        RenderAddWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, add_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (add_dialog_.OnMouseMove(lx, ly)) {
            add_host_.window.SetCursorShape(add_dialog_.CursorForPoint(lx, ly));
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, add_host_.window.DpiScale());
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(add_host_.window.Hwnd());
        };
        add_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        ApplyPendingDialogSubmissions();
        if (!add_dialog_.IsOpen()) {
            CloseSecondaryHost(add_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (add_dialog_.OnMouseWheel(delta_y)) {
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(add_host_.window.Hwnd());
        };
        if (add_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            ApplyPendingDialogSubmissions();
            if (!add_dialog_.IsOpen()) {
                CloseSecondaryHost(add_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                add_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (add_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        add_dialog_.Close();
        CloseSecondaryHost(add_host_);
        return true;
    };
    cb.on_destroyed = [this]() { add_host_.active = false; };

    if (EnsureSecondaryHost(add_host_, L"Add Torrent", 600, 416, std::move(cb), true)) {
        RenderAddWindow();
    }
}

void HarbourApp::HandleIncomingArgs(const std::vector<std::string>& args) {
    for (const auto& arg : args) {
        if (arg.starts_with("magnet:")) {
            OpenMagnetWindow(arg);
            break;
        }
        const std::filesystem::path p(arg);
        if (std::filesystem::exists(p) && p.extension() == ".torrent") {
            OpenTorrentFromPath(p);
            break;
        }
    }
    window_.RequestRedraw();
}

void HarbourApp::OpenMagnetWindow(std::string initial_text) {
    if (!session_) {
        return;
    }
    CloseSecondaryHost(add_host_);
    const auto cur_cfg = session_->CurrentSettings();
    add_dialog_.OpenMagnet(cur_cfg.download_dir, std::move(initial_text), cur_cfg.categories);
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && add_host_.active) {
            add_host_.backend.Resize(w, h);
            RenderAddWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (add_host_.active) {
            add_host_.backend.Resize(
                add_host_.window.ClientWidth(), add_host_.window.ClientHeight()
            );
            RenderAddWindow();
        }
    };
    cb.on_paint = [this]() { RenderAddWindow(); };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = add_dialog_.StepAnimation(dt, animations_enabled_);
        add_host_.window.SetAnimationActive(active);
        RenderAddWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, add_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (add_dialog_.OnMouseMove(lx, ly)) {
            add_host_.window.SetCursorShape(add_dialog_.CursorForPoint(lx, ly));
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, add_host_.window.DpiScale());
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(add_host_.window.Hwnd());
        };
        add_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        ApplyPendingDialogSubmissions();
        if (!add_dialog_.IsOpen()) {
            CloseSecondaryHost(add_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(add_host_.window.Hwnd());
        };
        if (add_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            ApplyPendingDialogSubmissions();
            if (!add_dialog_.IsOpen()) {
                CloseSecondaryHost(add_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                add_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (add_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        add_dialog_.Close();
        CloseSecondaryHost(add_host_);
        return true;
    };
    cb.on_destroyed = [this]() { add_host_.active = false; };

    if (EnsureSecondaryHost(add_host_, L"Add Magnet", 560, 224, std::move(cb), false)) {
        RenderAddWindow();
    }
}

void HarbourApp::OpenSettingsWindow() {
    if (!session_) {
        return;
    }
    if (settings_host_.active && settings_host_.window.Hwnd() != nullptr) {
        settings_host_.window.ShowAndRestore();
        SetForegroundWindow(settings_host_.window.Hwnd());
        settings_host_.window.RequestRedraw();
        return;
    }
    auto cur = session_->CurrentSettings();
    cur.theme_mode = theme_mode_;
    cur.dark_theme = dark_theme_;
    cur.close_to_tray = close_to_tray_;
    pre_settings_theme_mode_ = theme_mode_;
    const std::size_t filter_rules = snapshot_ ? snapshot_->ip_filter_rules : 0U;
    settings_dialog_.Open(cur, AreShellAssociationsRegistered(), filter_rules);
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && settings_host_.active) {
            settings_host_.backend.Resize(w, h);
            RenderSettingsWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (settings_host_.active) {
            settings_host_.backend.Resize(
                settings_host_.window.ClientWidth(), settings_host_.window.ClientHeight()
            );
            RenderSettingsWindow();
        }
    };
    cb.on_paint = [this]() { RenderSettingsWindow(); };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = settings_dialog_.StepAnimation(dt, animations_enabled_);
        settings_host_.window.SetAnimationActive(active);
        RenderSettingsWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (settings_dialog_.OnMouseMove(lx, ly)) {
            settings_host_.window.SetCursorShape(settings_dialog_.CursorForPoint(lx, ly));
            if (settings_dialog_.HasPendingTooltip()) {
                settings_host_.window.ScheduleHoverTimer(410);
            } else {
                settings_host_.window.CancelHoverTimer();
            }
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
        const ThemeMode was_mode = settings_dialog_.DraftThemeMode();
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(settings_host_.window.Hwnd());
        };
        auto pick_filter_file = [this]() {
            return Win32Window::BrowseFileDialog(
                settings_host_.window.Hwnd(),
                L"Select IP Blocklist File",
                L"IP Blocklists (*.p2p;*.dat;*.txt)",
                L"*.p2p;*.dat;*.txt"
            );
        };
        auto set_associations = [](bool enable) {
            if (enable) {
                (void)RegisterShellAssociations();
            } else {
                (void)UnregisterShellAssociations();
            }
            return AreShellAssociationsRegistered();
        };
        auto clear_banned = [this]() {
            if (session_) {
                session_->ClearBannedPeers();
            }
        };
        settings_dialog_.OnMouseDown(
            px / dpi, py / dpi, pick_folder, pick_filter_file, set_associations, clear_banned
        );
        const bool saved = ApplyPendingDialogSubmissions();
        if (!settings_dialog_.IsOpen()) {
            if (!saved) {
                ApplyThemeMode(pre_settings_theme_mode_);
            }
            CloseSecondaryHost(settings_host_);
            window_.RequestRedraw();
        } else {
            if (settings_dialog_.DraftThemeMode() != was_mode) {
                ApplyThemeMode(settings_dialog_.DraftThemeMode());
            }
            ResetCursorBlink();
            RenderSettingsWindow();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(settings_host_.window.Hwnd());
        };
        if (settings_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            const bool saved = ApplyPendingDialogSubmissions();
            if (!settings_dialog_.IsOpen()) {
                if (!saved) {
                    ApplyThemeMode(pre_settings_theme_mode_);
                }
                CloseSecondaryHost(settings_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderSettingsWindow();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (settings_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        settings_dialog_.Close();
        ApplyThemeMode(pre_settings_theme_mode_);
        CloseSecondaryHost(settings_host_);
        return true;
    };
    cb.on_destroyed = [this]() { settings_host_.active = false; };

    if (EnsureSecondaryHost(settings_host_, L"Settings", 620, 520, std::move(cb), false)) {
        RenderSettingsWindow();
    }
}

void HarbourApp::OpenCreateTorrentWindow() {
    if (!session_) {
        return;
    }
    if (create_host_.active && create_host_.window.Hwnd() != nullptr) {
        create_host_.window.ShowAndRestore();
        SetForegroundWindow(create_host_.window.Hwnd());
        create_host_.window.RequestRedraw();
        return;
    }
    create_dialog_.SetProgressWakeCallback([this]() {
        if (create_host_.active && create_host_.window.Hwnd() != nullptr) {
            create_host_.window.PostWake();
        }
    });
    create_dialog_.Open();
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && create_host_.active) {
            create_host_.backend.Resize(w, h);
            RenderCreateWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (create_host_.active) {
            create_host_.backend.Resize(
                create_host_.window.ClientWidth(), create_host_.window.ClientHeight()
            );
            RenderCreateWindow();
        }
    };
    cb.on_paint = [this]() { RenderCreateWindow(); };
    cb.on_wake = [this]() {
        ApplyPendingDialogSubmissions();
        if (!create_dialog_.IsOpen() && create_host_.active) {
            CloseSecondaryHost(create_host_);
            window_.RequestRedraw();
        } else if (create_host_.active) {
            RenderCreateWindow();
        }
    };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = create_dialog_.StepAnimation(dt, animations_enabled_);
        create_host_.window.SetAnimationActive(active);
        RenderCreateWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, create_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (create_dialog_.OnMouseMove(lx, ly)) {
            create_host_.window.SetCursorShape(create_dialog_.CursorForPoint(lx, ly));
            create_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, create_host_.window.DpiScale());
        auto pick_file = [this]() {
            return Win32Window::BrowseFileDialog(
                create_host_.window.Hwnd(),
                L"Select Source File",
                L"All Files (*.*)",
                L"*.*"
            );
        };
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(create_host_.window.Hwnd());
        };
        auto pick_save = [this](const std::wstring& def_name) {
            return Win32Window::SaveTorrentFileDialog(create_host_.window.Hwnd(), def_name);
        };
        create_dialog_.OnMouseDown(px / dpi, py / dpi, pick_file, pick_folder, pick_save);
        ApplyPendingDialogSubmissions();
        if (!create_dialog_.IsOpen()) {
            CloseSecondaryHost(create_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            RenderCreateWindow();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(create_host_.window.Hwnd());
        };
        if (create_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            ApplyPendingDialogSubmissions();
            if (!create_dialog_.IsOpen()) {
                CloseSecondaryHost(create_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderCreateWindow();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (create_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            create_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        create_dialog_.Close();
        CloseSecondaryHost(create_host_);
        return true;
    };
    cb.on_destroyed = [this]() { create_host_.active = false; };

    if (EnsureSecondaryHost(create_host_, L"Create Torrent", 560, 490, std::move(cb), false)) {
        RenderCreateWindow();
    }
}

void HarbourApp::RenderCreateWindow() {
    if (!create_host_.active || create_host_.window.IsMinimized() || !create_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = create_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, create_host_.window.DpiScale());
    const float logical_w = static_cast<float>(create_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(create_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    create_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_, cursor_visible_);
    canvas->restore();
    create_host_.backend.EndFrame();
    create_host_.window.SetAnimationActive(create_dialog_.IsAnimating());
}

void HarbourApp::OpenLabelWindow(bool is_category) {
    if (!session_) {
        return;
    }
    CloseSecondaryHost(label_host_);
    if (is_category) {
        label_dialog_.OpenCategory();
    } else {
        label_dialog_.OpenTag();
    }
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && label_host_.active) {
            label_host_.backend.Resize(w, h);
            RenderLabelWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (label_host_.active) {
            label_host_.backend.Resize(
                label_host_.window.ClientWidth(), label_host_.window.ClientHeight()
            );
            RenderLabelWindow();
        }
    };
    cb.on_paint = [this]() { RenderLabelWindow(); };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, label_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (label_dialog_.OnMouseMove(lx, ly)) {
            label_host_.window.SetCursorShape(label_dialog_.CursorForPoint(lx, ly));
            label_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, label_host_.window.DpiScale());
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(label_host_.window.Hwnd());
        };
        label_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        ApplyPendingDialogSubmissions();
        if (!label_dialog_.IsOpen()) {
            CloseSecondaryHost(label_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            RenderLabelWindow();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(label_host_.window.Hwnd());
        };
        if (label_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            ApplyPendingDialogSubmissions();
            if (!label_dialog_.IsOpen()) {
                CloseSecondaryHost(label_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderLabelWindow();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (label_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            label_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        label_dialog_.Close();
        CloseSecondaryHost(label_host_);
        return true;
    };
    cb.on_destroyed = [this]() { label_host_.active = false; };

    const std::wstring title = is_category ? L"Add Category" : L"Add Tag";
    const int height = is_category ? 204 : 152;
    if (EnsureSecondaryHost(label_host_, title, 440, height, std::move(cb), false)) {
        RenderLabelWindow();
    }
}

void HarbourApp::RenderLabelWindow() {
    if (!label_host_.active || label_host_.window.IsMinimized() || !label_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = label_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, label_host_.window.DpiScale());
    const float logical_w = static_cast<float>(label_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(label_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    label_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_, cursor_visible_);
    canvas->restore();
    label_host_.backend.EndFrame();
}

void HarbourApp::OpenOptionsWindow() {
    if (!session_ || !snapshot_) {
        return;
    }
    const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_);
    if (sel == nullptr) {
        return;
    }
    CloseSecondaryHost(options_host_);
    options_dialog_.Open(*sel);
    ResetCursorBlink();

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && options_host_.active) {
            options_host_.backend.Resize(w, h);
            RenderOptionsWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (options_host_.active) {
            options_host_.backend.Resize(
                options_host_.window.ClientWidth(), options_host_.window.ClientHeight()
            );
            RenderOptionsWindow();
        }
    };
    cb.on_paint = [this]() { RenderOptionsWindow(); };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = options_dialog_.StepAnimation(dt, animations_enabled_);
        options_host_.window.SetAnimationActive(active);
        RenderOptionsWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, options_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (options_dialog_.OnMouseMove(lx, ly)) {
            options_host_.window.SetCursorShape(options_dialog_.CursorForPoint(lx, ly));
            options_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, options_host_.window.DpiScale());
        options_dialog_.OnMouseDown(px / dpi, py / dpi);
        ApplyPendingDialogSubmissions();
        if (!options_dialog_.IsOpen()) {
            CloseSecondaryHost(options_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            RenderOptionsWindow();
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (options_dialog_.OnMouseWheel(delta_y)) {
            options_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(options_host_.window.Hwnd());
        };
        if (options_dialog_.OnKeyDown(vk, ctrl, shift, get_clip)) {
            ApplyPendingDialogSubmissions();
            if (!options_dialog_.IsOpen()) {
                CloseSecondaryHost(options_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderOptionsWindow();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (options_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            options_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        options_dialog_.Close();
        CloseSecondaryHost(options_host_);
        return true;
    };
    cb.on_destroyed = [this]() { options_host_.active = false; };

    if (EnsureSecondaryHost(options_host_, L"Torrent Options", 560, 450, std::move(cb), false)) {
        RenderOptionsWindow();
    }
}

void HarbourApp::RenderOptionsWindow() {
    if (!options_host_.active || options_host_.window.IsMinimized() || !options_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = options_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, options_host_.window.DpiScale());
    const float logical_w = static_cast<float>(options_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(options_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    options_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_, cursor_visible_);
    canvas->restore();
    options_host_.backend.EndFrame();
    options_host_.window.SetAnimationActive(options_dialog_.IsAnimating());
}

bool HarbourApp::EnsureSecondaryHost(
    SecondaryHost& host,
    const std::wstring& title,
    int width,
    int height,
    Win32Callbacks callbacks,
    bool resizable
) {
    if (host.active && host.window.Hwnd() != nullptr) {
        host.window.SetWindowTitle(title);
        host.window.SetDarkTitleBar(dark_theme_);
        host.window.ShowAndRestore();
        SetForegroundWindow(host.window.Hwnd());
        return true;
    }
    Win32WindowOptions opts;
    opts.is_main_window = false;
    opts.resizable = resizable;
    opts.owner = window_.Hwnd();
    if (!host.window.Create(title, width, height, std::move(callbacks), opts)) {
        return false;
    }
    host.window.SetDarkTitleBar(dark_theme_);
    if (!host.backend.Initialize(
            host.window.Hwnd(), host.window.ClientWidth(), host.window.ClientHeight()
        )) {
        host.window.Destroy();
        return false;
    }
    host.active = true;
    return true;
}

void HarbourApp::CloseSecondaryHost(SecondaryHost& host) noexcept {
    if (!host.active && host.window.Hwnd() == nullptr) {
        return;
    }
    host.active = false;
    host.backend.Shutdown();
    host.window.Destroy();
}

void HarbourApp::RenderAddWindow() {
    if (!add_host_.active || add_host_.window.IsMinimized() || !add_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = add_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, add_host_.window.DpiScale());
    const float logical_w = static_cast<float>(add_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(add_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    add_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_, cursor_visible_);
    canvas->restore();
    add_host_.backend.EndFrame();
    add_host_.window.SetAnimationActive(add_dialog_.IsAnimating());
}

void HarbourApp::RenderSettingsWindow() {
    if (!settings_host_.active || settings_host_.window.IsMinimized() ||
        !settings_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = settings_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
    const float logical_w = static_cast<float>(settings_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(settings_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    settings_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_, cursor_visible_);
    canvas->restore();
    settings_host_.backend.EndFrame();
    settings_host_.window.SetAnimationActive(settings_dialog_.IsAnimating());
}

void HarbourApp::UpdateAnimationTargets() {
    const auto now = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < toolbar_buttons_.size() && i < toolbar_hover_anim_.size(); ++i) {
        const auto& btn = toolbar_buttons_[i];
        const bool is_hovered = btn.rect.contains(mouse_x_, mouse_y_) && btn.enabled;
        toolbar_hover_anim_[i].lambda =
            is_hovered ? AnimTiming::kHoverInLambda : AnimTiming::kFastLambda;
        toolbar_hover_anim_[i].SetTarget(is_hovered ? 1.0F : 0.0F);
    }
    for (std::size_t i = 0; i < sidebar_item_rects_.size() && i < sidebar_hover_anim_.size(); ++i) {
        const bool selected = (static_cast<std::size_t>(active_filter_) == i);
        const bool hovered = sidebar_item_rects_[i].contains(mouse_x_, mouse_y_);
        const bool target_on = hovered && !selected;
        sidebar_hover_anim_[i].lambda =
            target_on ? AnimTiming::kHoverInLambda : AnimTiming::kFastLambda;
        sidebar_hover_anim_[i].SetTarget(target_on ? 1.0F : 0.0F);
    }
    for (std::size_t i = 0; i < inspector_tab_rects_.size() && i < tab_hover_anim_.size(); ++i) {
        const bool active = inspector_open_ && (i == static_cast<std::size_t>(inspector_tab_));
        const bool hov = inspector_tab_rects_[i].contains(mouse_x_, mouse_y_);
        const bool target_on = hov && !active;
        tab_hover_anim_[i].lambda =
            target_on ? AnimTiming::kHoverInLambda : AnimTiming::kFastLambda;
        tab_hover_anim_[i].SetTarget(target_on ? 1.0F : 0.0F);
    }

    if (context_menu_open_) {
        context_menu_reveal_.SetTarget(1.0F);
    }
    if (!context_menu_open_ && !active_dropdown_.open && hovered_tooltip_.has_value() &&
        (now - tooltip_hover_since_) >= std::chrono::milliseconds(400)) {
        tooltip_fade_.SetTarget(1.0F);
    } else {
        tooltip_fade_.Snap(0.0F);
    }
}

bool HarbourApp::StepAnimations(float dt) noexcept {
    bool active = false;
    active |= tab_indicator_x_.Step(dt, animations_enabled_);
    for (auto& anim : tab_hover_anim_) {
        active |= anim.Step(dt, animations_enabled_);
    }
    active |= sidebar_pill_y_.Step(dt, animations_enabled_);
    for (auto& anim : sidebar_hover_anim_) {
        active |= anim.Step(dt, animations_enabled_);
    }
    for (auto& anim : toolbar_hover_anim_) {
        active |= anim.Step(dt, animations_enabled_);
    }
    active |= tooltip_fade_.Step(dt, animations_enabled_);
    active |= context_menu_reveal_.Step(dt, animations_enabled_);
    if (context_menu_open_) {
        for (auto& item : context_menu_items_) {
            if (item.checkable) {
                active |= item.check_anim.Step(dt, animations_enabled_);
            }
        }
    }
    active |= seq_checkbox_anim_.Step(dt, animations_enabled_);
    for (auto& anim : file_check_anims_) {
        active |= anim.Step(dt, animations_enabled_);
    }
    active |= table_scroll_.StepAnimation(dt, animations_enabled_);
    active |= sidebar_scroll_.StepAnimation(dt, animations_enabled_);
    active |= inspector_scroll_.StepAnimation(dt, animations_enabled_);
    return active;
}

void HarbourApp::OnCursorTick() {
    cursor_visible_ = !cursor_visible_;
    if (search_input_.focused) {
        window_.RequestRedraw();
    }
    if (add_host_.active) {
        add_host_.window.RequestRedraw();
    }
    if (settings_host_.active) {
        settings_host_.window.RequestRedraw();
    }
    if (create_host_.active) {
        create_host_.window.RequestRedraw();
    }
    if (label_host_.active) {
        label_host_.window.RequestRedraw();
    }
    if (options_host_.active) {
        options_host_.window.RequestRedraw();
    }
}

void HarbourApp::ResetCursorBlink() noexcept {
    cursor_visible_ = true;
    window_.ResetCursorTimer(700);
}

void HarbourApp::ApplyThemeMode(ThemeMode mode) {
    theme_mode_ = mode;
    const bool dark =
        (mode == ThemeMode::System) ? SystemPrefersDarkTheme() : (mode == ThemeMode::Dark);
    ApplyTheme(dark);
}

void HarbourApp::ApplyTheme(bool dark) {
    if (dark_theme_ == dark) {
        return;
    }
    dark_theme_ = dark;
    palette_ = dark_theme_ ? ThemePalette::Dark() : ThemePalette::Light();
    window_.SetDarkTitleBar(dark_theme_);
    window_.RequestRedraw();
    if (add_host_.active) {
        add_host_.window.SetDarkTitleBar(dark_theme_);
        add_host_.window.RequestRedraw();
    }
    if (settings_host_.active) {
        settings_host_.window.SetDarkTitleBar(dark_theme_);
        settings_host_.window.RequestRedraw();
    }
    if (remove_host_.active) {
        remove_host_.window.SetDarkTitleBar(dark_theme_);
        remove_host_.window.RequestRedraw();
    }
    if (create_host_.active) {
        create_host_.window.SetDarkTitleBar(dark_theme_);
        create_host_.window.RequestRedraw();
    }
    if (label_host_.active) {
        label_host_.window.SetDarkTitleBar(dark_theme_);
        label_host_.window.RequestRedraw();
    }
    if (options_host_.active) {
        options_host_.window.SetDarkTitleBar(dark_theme_);
        options_host_.window.RequestRedraw();
    }
}

void HarbourApp::OpenRemoveWindow(bool default_delete_files) {
    if (!session_ || !snapshot_ || selected_ids_.empty()) {
        return;
    }
    std::vector<TorrentId> ids;
    std::string summary_name;
    for (const auto& t : snapshot_->torrents) {
        if (selected_ids_.contains(t.id)) {
            if (summary_name.empty()) {
                summary_name = t.name;
            }
            ids.push_back(t.id);
        }
    }
    if (ids.empty()) {
        return;
    }
    CloseSecondaryHost(remove_host_);
    remove_dialog_.Open(std::move(ids), std::move(summary_name), default_delete_files);

    Win32Callbacks cb;
    cb.on_resize = [this](int w, int h, bool minimized) {
        if (!minimized && remove_host_.active) {
            remove_host_.backend.Resize(w, h);
            RenderRemoveWindow();
        }
    };
    cb.on_dpi_changed = [this](float) {
        if (remove_host_.active) {
            remove_host_.backend.Resize(
                remove_host_.window.ClientWidth(), remove_host_.window.ClientHeight()
            );
            RenderRemoveWindow();
        }
    };
    cb.on_paint = [this]() { RenderRemoveWindow(); };
    cb.on_animation_tick = [this]() {
        static auto prev = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        const bool active = remove_dialog_.StepAnimation(dt, animations_enabled_);
        remove_host_.window.SetAnimationActive(active);
        RenderRemoveWindow();
    };
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, remove_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (remove_dialog_.OnMouseMove(lx, ly)) {
            remove_host_.window.SetCursorShape(remove_dialog_.CursorForPoint(lx, ly));
            remove_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, remove_host_.window.DpiScale());
        remove_dialog_.OnMouseDown(px / dpi, py / dpi);
        ApplyPendingDialogSubmissions();
        if (!remove_dialog_.IsOpen()) {
            CloseSecondaryHost(remove_host_);
            window_.RequestRedraw();
        } else {
            remove_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (!down) {
            return;
        }
        if (remove_dialog_.OnKeyDown(vk)) {
            ApplyPendingDialogSubmissions();
            if (!remove_dialog_.IsOpen()) {
                CloseSecondaryHost(remove_host_);
                window_.RequestRedraw();
            } else {
                remove_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_close_requested = [this]() {
        remove_dialog_.Close();
        CloseSecondaryHost(remove_host_);
        return true;
    };
    cb.on_destroyed = [this]() { remove_host_.active = false; };

    if (EnsureSecondaryHost(remove_host_, L"Remove Torrent", 420, 160, std::move(cb), false)) {
        RenderRemoveWindow();
    }
}

void HarbourApp::RenderRemoveWindow() {
    if (!remove_host_.active || remove_host_.window.IsMinimized() || !remove_dialog_.IsOpen()) {
        return;
    }
    SkCanvas* canvas = remove_host_.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, remove_host_.window.DpiScale());
    const float logical_w = static_cast<float>(remove_host_.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(remove_host_.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    remove_dialog_.Draw(canvas, logical_w, logical_h, font_body_, palette_);
    canvas->restore();
    remove_host_.backend.EndFrame();
    remove_host_.window.SetAnimationActive(remove_dialog_.IsAnimating());
}

void HarbourApp::OpenHeaderColumnMenu(float x, float y) {
    struct HeaderColDef {
        std::string_view label;
        std::size_t col;
    };
    static constexpr std::array<HeaderColDef, 11> kToggleCols{{
        {"#", 0},
        {"Size", 2},
        {"Progress", 3},
        {"Status", 4},
        {"Seeds", 5},
        {"Peers", 6},
        {"Down Speed", 7},
        {"Up Speed", 8},
        {"ETA", 9},
        {"Ratio", 10},
        {"Category", 11}
    }};
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_.clear();
    for (const auto& def : kToggleCols) {
        context_menu_items_.push_back(ContextMenuItem::Check(
            std::string(def.label), static_cast<int>(100U + def.col), visible_cols_[def.col]
        ));
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(
        ContextMenuItem::Action("Reset Column Widths", 112, IconId::Refresh)
    );
    LayoutContextMenu(
        context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h, font_body_, 196.0F
    );
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OpenRowContextMenu(float x, float y) {
    const TorrentSnapshot* sel = snapshot_ ? PrimarySelectedTorrent(*snapshot_) : nullptr;
    const bool is_seq = sel != nullptr && sel->sequential;
    const SessionSettings cur_cfg = session_ ? session_->CurrentSettings() : SessionSettings{};
    context_categories_.clear();
    context_tags_.clear();

    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_ = {
        ContextMenuItem::Action("Resume", 1, IconId::Play),
        ContextMenuItem::Action("Pause", 2, IconId::Pause),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Move to Top", 20, IconId::ChevronUp),
        ContextMenuItem::Action("Move Up", 21, IconId::ArrowUp),
        ContextMenuItem::Action("Move Down", 22, IconId::ArrowDown),
        ContextMenuItem::Action("Move to Bottom", 23, IconId::ChevronDown),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Force Recheck", 3, IconId::Refresh),
        ContextMenuItem::Action("Force Reannounce", 4, IconId::Activity),
        ContextMenuItem::Check("Sequential order", 5, is_seq),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Move Storage...", 6, IconId::Folder),
        ContextMenuItem::Action("Open Save Folder", 7, IconId::Folder),
        ContextMenuItem::Action("Torrent Options...", 12, IconId::Settings),
        ContextMenuItem::Separator(),
        ContextMenuItem::Check("Category: None", 200, sel != nullptr && sel->category.empty()),
    };
    for (std::size_t i = 0; i < cur_cfg.categories.size() && i < 20U; ++i) {
        const auto& name = cur_cfg.categories[i].name;
        context_categories_.push_back(name);
        context_menu_items_.push_back(ContextMenuItem::Check(
            "Category: " + name,
            static_cast<int>(201U + i),
            sel != nullptr && sel->category == name
        ));
    }
    if (!cur_cfg.tags.empty()) {
        context_menu_items_.push_back(ContextMenuItem::Separator());
        for (std::size_t i = 0; i < cur_cfg.tags.size() && i < 20U; ++i) {
            const auto& tag = cur_cfg.tags[i];
            context_tags_.push_back(tag);
            const bool has_tag =
                sel != nullptr && std::ranges::find(sel->tags, tag) != sel->tags.end();
            context_menu_items_.push_back(ContextMenuItem::Check(
                "Tag: " + tag,
                static_cast<int>(300U + i),
                has_tag
            ));
        }
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Action("Copy Magnet Link", 8, IconId::Magnet));
    context_menu_items_.push_back(ContextMenuItem::Action("Copy Info Hash", 9, IconId::Copy));
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Action("Remove...", 10, IconId::Trash));
    context_menu_items_.push_back(
        ContextMenuItem::Action("Remove + Delete Data...", 11, IconId::Trash, true)
    );
    LayoutContextMenu(
        context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h, font_body_, 224.0F
    );
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::ScrollTableRowIntoView(std::size_t row_idx) noexcept {
    const float body_h = std::max(0.0F, table_rect_.height() - kTableHeaderH);
    const float row_top = static_cast<float>(row_idx) * kTableRowH;
    const float row_bot = row_top + kTableRowH;
    if (row_top < table_scroll_.target_offset_y) {
        table_scroll_.ScrollToSmooth(row_top, animations_enabled_);
    } else if (row_bot > table_scroll_.target_offset_y + body_h) {
        table_scroll_.ScrollToSmooth(row_bot - body_h, animations_enabled_);
    }
}

void HarbourApp::SaveUiStateNow() const noexcept {
    if (ui_state_path_.empty()) {
        return;
    }
    UiState state;
    const WindowPlacementState wp = window_.GetPlacementState();
    state.has_window_rect = true;
    state.window_x = wp.x;
    state.window_y = wp.y;
    state.window_w = wp.width;
    state.window_h = wp.height;
    state.window_maximized = wp.maximized;
    state.split_bottom_height = split_.bottom_height;
    state.inspector_open = inspector_open_;
    state.sidebar_visible = sidebar_visible_;
    state.sort_column = sort_column_;
    state.sort_ascending = sort_ascending_;
    state.custom_col_widths = custom_col_widths_;
    state.visible_cols = visible_cols_;
    state.visible_cols[1] = true;
    (void)SaveUiStateAtomic(ui_state_path_, state);
}

void HarbourApp::PauseSelected() {
    if (!session_) {
        return;
    }
    for (TorrentId id : selected_ids_) {
        session_->PauseTorrent(id);
    }
}

void HarbourApp::ResumeSelected() {
    if (!session_) {
        return;
    }
    for (TorrentId id : selected_ids_) {
        session_->ResumeTorrent(id);
    }
}

void HarbourApp::RemoveSelected(bool delete_files) {
    if (!session_) {
        return;
    }
    for (TorrentId id : selected_ids_) {
        session_->RemoveTorrent(id, delete_files);
    }
    selected_ids_.clear();
}

void HarbourApp::ExecuteContextAction(int action) {
    if (!session_) {
        return;
    }
    if (action == 1) {
        ResumeSelected();
    } else if (action == 2) {
        PauseSelected();
    } else if (action == 3) {
        for (TorrentId id : selected_ids_) {
            session_->ForceRecheck(id);
        }
    } else if (action == 4) {
        for (TorrentId id : selected_ids_) {
            session_->ForceReannounce(id);
        }
    } else if (action == 5 && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            session_->SetSequential(sel->id, !sel->sequential);
        }
    } else if (action == 6) {
        if (auto dir = Win32Window::BrowseFolderDialog(window_.Hwnd())) {
            for (TorrentId id : selected_ids_) {
                session_->MoveStorage(id, *dir);
            }
        }
    } else if (action == 7 && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            ShellExecuteW(
                window_.Hwnd(), L"open", ToWide(sel->save_path).c_str(), nullptr, nullptr, SW_SHOWNORMAL
            );
        }
    } else if (action == 8 && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            Win32Window::SetClipboardText(window_.Hwnd(), sel->magnet_uri);
        }
    } else if (action == 9 && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            Win32Window::SetClipboardText(window_.Hwnd(), sel->info_hash_hex);
        }
    } else if (action == 10) {
        OpenRemoveWindow(false);
    } else if (action == 11) {
        OpenRemoveWindow(true);
    } else if (action == 12) {
        OpenOptionsWindow();
    } else if (action == 400 && !context_peer_address_.empty()) {
        std::string ip_only = context_peer_address_;
        if (const std::size_t c = ip_only.rfind(':'); c != std::string::npos) {
            ip_only = ip_only.substr(0, c);
        }
        session_->BanPeerIp(std::move(ip_only));
    } else if (action == 401 && !context_peer_address_.empty()) {
        Win32Window::SetClipboardText(window_.Hwnd(), context_peer_address_);
    } else if (action >= 20 && action <= 23) {
        const QueueMove mv = static_cast<QueueMove>(action - 20);
        for (TorrentId id : selected_ids_) {
            session_->MoveTorrentQueue(id, mv);
        }
    } else if (action >= 100 && action <= 111 && action != 101) {
        const auto col = static_cast<std::size_t>(action - 100);
        visible_cols_[col] = !visible_cols_[col];
    } else if (action == 112) {
        custom_col_widths_.fill(0.0F);
    } else if (action == 500) {
        if (auto path = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
            OpenTorrentFromPath(*path);
        }
    } else if (action == 501) {
        const std::string clip = Win32Window::GetClipboardText(window_.Hwnd());
        const std::string prefill = clip.starts_with("magnet:") ? clip : std::string{};
        OpenMagnetWindow(prefill);
    } else if (action == 502) {
        OpenCreateTorrentWindow();
    } else if (action == 503) {
        allow_background_quit_ = true;
        window_.RequestQuit();
    } else if (action == 510) {
        sidebar_visible_ = !sidebar_visible_;
        RebuildLayout();
    } else if (action == 511) {
        inspector_open_ = !inspector_open_;
        RebuildLayout();
    } else if (action == 520) {
        OpenSettingsWindow();
    } else if (action == 200) {
        for (TorrentId id : selected_ids_) {
            session_->SetTorrentCategory(id, {});
        }
    } else if (action >= 201 && action < 201 + static_cast<int>(context_categories_.size())) {
        const std::string& cat = context_categories_[static_cast<std::size_t>(action - 201)];
        for (TorrentId id : selected_ids_) {
            session_->SetTorrentCategory(id, cat);
        }
    } else if (action >= 300 && action < 300 + static_cast<int>(context_tags_.size()) && snapshot_) {
        const std::string& tag = context_tags_[static_cast<std::size_t>(action - 300)];
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            const bool has_tag = std::ranges::find(sel->tags, tag) != sel->tags.end();
            for (TorrentId id : selected_ids_) {
                if (has_tag) {
                    session_->RemoveTorrentTag(id, tag);
                } else {
                    session_->AddTorrentTag(id, tag);
                }
            }
        }
    }
}

std::vector<const TorrentSnapshot*> HarbourApp::FilteredAndSortedRows(
    const SessionSnapshot& snap
) const {
    std::vector<const TorrentSnapshot*> out;
    out.reserve(snap.torrents.size());

    for (const auto& t : snap.torrents) {
        bool keep = true;
        switch (active_filter_) {
        case SidebarFilter::All:
            break;
        case SidebarFilter::Downloading:
            keep = (t.state == TorrentState::Downloading ||
                    t.state == TorrentState::FetchingMetadata);
            break;
        case SidebarFilter::Seeding:
            keep = (t.state == TorrentState::Seeding);
            break;
        case SidebarFilter::Completed:
            keep = (t.progress >= 0.9999 && t.wanted_bytes > 0);
            break;
        case SidebarFilter::Resumed:
            keep = (t.state != TorrentState::Paused && t.state != TorrentState::Error);
            break;
        case SidebarFilter::Paused:
            keep = (t.state == TorrentState::Paused);
            break;
        case SidebarFilter::Active:
            keep = (t.download_bps > 1.0 || t.upload_bps > 1.0);
            break;
        case SidebarFilter::Inactive:
            keep = (t.download_bps <= 1.0 && t.upload_bps <= 1.0);
            break;
        case SidebarFilter::Stalled:
            keep = IsTorrentStalled(t);
            break;
        case SidebarFilter::Checking:
            keep = (t.state == TorrentState::Checking);
            break;
        case SidebarFilter::Errored:
            keep = (t.state == TorrentState::Error);
            break;
        case SidebarFilter::Uncategorized:
            keep = t.category.empty();
            break;
        case SidebarFilter::Category:
            keep = (t.category == active_category_);
            break;
        case SidebarFilter::Untagged:
            keep = t.tags.empty();
            break;
        case SidebarFilter::Tag:
            keep = (std::ranges::find(t.tags, active_tag_) != t.tags.end());
            break;
        case SidebarFilter::Trackerless:
            keep = t.trackers.empty();
            break;
        case SidebarFilter::TrackerError:
            keep = std::ranges::any_of(t.trackers, [](const auto& tr) {
                return ContainsCaseInsensitive(tr.status, "error") ||
                       ContainsCaseInsensitive(tr.status, "fail");
            });
            break;
        case SidebarFilter::TrackerHost:
            keep = std::ranges::any_of(t.trackers, [this](const auto& tr) {
                return ExtractTrackerHost(tr.url) == active_tracker_;
            });
            break;
        }
        if (!keep) {
            continue;
        }
        if (!search_input_.text.empty()) {
            bool match = false;
            if (filter_by_ == SearchFilterBy::Name) {
                match = ContainsCaseInsensitive(t.name, search_input_.text);
            } else if (filter_by_ == SearchFilterBy::Category) {
                match = ContainsCaseInsensitive(t.category, search_input_.text);
            } else if (filter_by_ == SearchFilterBy::Tracker) {
                match = std::ranges::any_of(t.trackers, [this](const auto& tr) {
                    return ContainsCaseInsensitive(tr.url, search_input_.text);
                });
            } else if (filter_by_ == SearchFilterBy::SavePath) {
                match = ContainsCaseInsensitive(t.save_path, search_input_.text);
            }
            if (!match) {
                continue;
            }
        }
        out.push_back(&t);
    }

    std::sort(out.begin(), out.end(), [this](const TorrentSnapshot* a, const TorrentSnapshot* b) {
        int cmp = 0;
        switch (sort_column_) {
        case 0:
            cmp = (a->queue_position < b->queue_position)
                ? -1
                : (a->queue_position > b->queue_position ? 1 : 0);
            break;
        case 1:
            cmp = a->name.compare(b->name);
            break;
        case 2:
            cmp = (a->wanted_bytes < b->wanted_bytes) ? -1 : (a->wanted_bytes > b->wanted_bytes ? 1 : 0);
            break;
        case 3:
            cmp = (a->progress < b->progress) ? -1 : (a->progress > b->progress ? 1 : 0);
            break;
        case 4:
            cmp = (static_cast<int>(a->state) < static_cast<int>(b->state))
                ? -1
                : (static_cast<int>(a->state) > static_cast<int>(b->state) ? 1 : 0);
            break;
        case 5:
            cmp = (a->connected_seeds < b->connected_seeds)
                ? -1
                : (a->connected_seeds > b->connected_seeds ? 1 : 0);
            break;
        case 6:
            cmp = (a->connected_peers < b->connected_peers)
                ? -1
                : (a->connected_peers > b->connected_peers ? 1 : 0);
            break;
        case 7:
            cmp = (a->download_bps < b->download_bps) ? -1 : (a->download_bps > b->download_bps ? 1 : 0);
            break;
        case 8:
            cmp = (a->upload_bps < b->upload_bps) ? -1 : (a->upload_bps > b->upload_bps ? 1 : 0);
            break;
        case 9:
            cmp = (a->eta_seconds < b->eta_seconds) ? -1 : (a->eta_seconds > b->eta_seconds ? 1 : 0);
            break;
        case 10:
            cmp = (a->uploaded_bytes < b->uploaded_bytes)
                ? -1
                : (a->uploaded_bytes > b->uploaded_bytes ? 1 : 0);
            break;
        default:
            cmp = a->category.compare(b->category);
            break;
        }
        if (cmp == 0) {
            return a->id < b->id;
        }
        return sort_ascending_ ? (cmp < 0) : (cmp > 0);
    });

    return out;
}

const TorrentSnapshot* HarbourApp::PrimarySelectedTorrent(const SessionSnapshot& snap) const {
    if (selected_ids_.empty()) {
        return nullptr;
    }
    for (const auto& t : snap.torrents) {
        if (selected_ids_.contains(t.id)) {
            return &t;
        }
    }
    return nullptr;
}

bool HarbourApp::ApplyPendingDialogSubmissions() {
    if (!session_) {
        return false;
    }
    bool settings_saved = false;
    if (auto sub = add_dialog_.TakeSubmission()) {
        if (sub->is_magnet) {
            if (auto res = session_->AddMagnet(sub->magnet_uri, sub->save_dir, sub->category)) {
                selected_ids_.clear();
                selected_ids_.insert(*res);
            }
        } else {
            if (auto res = session_->AddTorrentFile(
                    sub->torrent_path, sub->save_dir, sub->priorities, sub->category
                )) {
                selected_ids_.clear();
                selected_ids_.insert(*res);
            }
        }
    }
    if (auto csub = create_dialog_.TakeSubmission()) {
        if (csub->start_seeding) {
            if (auto res = session_->AddTorrentBytes(csub->torrent_bytes, csub->source_save_dir)) {
                selected_ids_.clear();
                selected_ids_.insert(*res);
            }
        }
    }
    if (auto lsub = label_dialog_.TakeSubmission()) {
        if (lsub->is_category) {
            session_->AddCategory(CategoryConfig{std::move(lsub->name), std::move(lsub->save_path)});
        } else {
            session_->AddGlobalTag(std::move(lsub->name));
        }
    }
    if (auto osub = options_dialog_.TakeSubmission()) {
        session_->SetTorrentRateLimits(
            osub->torrent_id, osub->download_limit_bps, osub->upload_limit_bps
        );
        session_->SetTorrentSeedingOverrides(
            osub->torrent_id, osub->seed_ratio_override, osub->seed_time_override_minutes
        );
        session_->SetTorrentTrackers(osub->torrent_id, std::move(osub->trackers));
        session_->SetTorrentWebSeeds(osub->torrent_id, std::move(osub->web_seeds));
        if (osub->manual_peer.has_value()) {
            session_->AddTorrentPeer(osub->torrent_id, *osub->manual_peer);
        }
    }
    if (auto cfg = settings_dialog_.TakeSavedSettings()) {
        close_to_tray_ = cfg->close_to_tray;
        ApplyThemeMode(cfg->theme_mode);
        cfg->dark_theme = dark_theme_;
        session_->UpdateSettings(std::move(*cfg));
        settings_saved = true;
    }
    if (auto dec = remove_dialog_.TakeDecision()) {
        for (TorrentId id : dec->ids) {
            session_->RemoveTorrent(id, dec->delete_files);
            selected_ids_.erase(id);
        }
    }
    return settings_saved;
}

} // namespace harbour
