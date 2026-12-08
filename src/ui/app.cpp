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

constexpr float kTableHeaderH = 26.0F;
constexpr float kTableRowH = 32.0F;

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
    case TorrentState::FetchingMetadata:
    case TorrentState::Checking:
        return palette.status_downloading;
    case TorrentState::Seeding:
        return palette.status_seeding;
    case TorrentState::Paused:
        return palette.status_paused;
    case TorrentState::Error:
        return palette.status_error;
    }
    return palette.accent_primary;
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
    dark_theme_ = active_settings.dark_theme;
    pre_settings_dark_theme_ = dark_theme_;
    palette_ = dark_theme_ ? ThemePalette::Dark() : ThemePalette::Light();

    ui_state_path_ = initial_settings.state_dir / "ui_state.dat";
    UiState restored_ui;
    if (auto loaded_ui = LoadUiState(ui_state_path_); loaded_ui.has_value()) {
        restored_ui = *loaded_ui;
        split_.bottom_height = restored_ui.split_bottom_height;
        sort_column_ = restored_ui.sort_column;
        sort_ascending_ = restored_ui.sort_ascending;
        custom_col_widths_ = restored_ui.custom_col_widths;
        visible_cols_ = restored_ui.visible_cols;
        visible_cols_[0] = true;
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
    callbacks.on_tray_activate = [this]() { window_.RequestRedraw(); };
    callbacks.on_tray_command = [this](std::uint32_t cmd) { OnTrayCommand(cmd); };
    callbacks.on_close_requested = [this]() {
        if (allow_background_quit_) {
            return false;
        }
        return false;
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

    search_input_.placeholder = "Search";
    snapshot_ = session_->GetSnapshot();
    session_->SetSnapshotCallback([this]() { window_.PostWake(); });

    last_chart_sample_ = std::chrono::steady_clock::now();
    last_anim_time_ = last_chart_sample_;
    animations_enabled_ = Win32Window::SystemAnimationsEnabled();
    ResetCursorBlink();

    for (const auto& arg : initial_args) {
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
    font_small_ = SkFont(regular, 11.5F);
    font_small_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font_header_ = SkFont(semibold, 12.0F);
    font_header_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font_title_ = SkFont(bold, 16.0F);
    font_title_.setEdging(SkFont::Edging::kSubpixelAntiAlias);
}

void HarbourApp::RebuildLayout() {
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    layout_root_.ClearChildren();
    layout_root_.SetFlexDirection(YGFlexDirectionColumn);

    auto toolbar = std::make_unique<YogaNode>();
    toolbar->SetHeight(48.0F);
    auto* toolbar_ptr = layout_root_.AddChild(std::move(toolbar));

    auto body = std::make_unique<YogaNode>();
    body->SetFlexDirection(YGFlexDirectionRow);
    body->SetFlexGrow(1.0F);

    auto sidebar = std::make_unique<YogaNode>();
    sidebar->SetWidth(192.0F);
    auto* sidebar_ptr = body->AddChild(std::move(sidebar));

    auto content = std::make_unique<YogaNode>();
    content->SetFlexDirection(YGFlexDirectionColumn);
    content->SetFlexGrow(1.0F);

    auto table = std::make_unique<YogaNode>();
    table->SetFlexGrow(1.0F);
    auto* table_ptr = content->AddChild(std::move(table));

    auto split = std::make_unique<YogaNode>();
    split->SetHeight(4.0F);
    auto* split_ptr = content->AddChild(std::move(split));

    auto inspector = std::make_unique<YogaNode>();
    inspector->SetHeight(split_.bottom_height);
    auto* inspector_ptr = content->AddChild(std::move(inspector));

    body->AddChild(std::move(content));
    layout_root_.AddChild(std::move(body));
    layout_root_.Calculate(logical_w, logical_h);

    toolbar_rect_ = ToSkRect(toolbar_ptr->AbsoluteRect());
    sidebar_rect_ = ToSkRect(sidebar_ptr->AbsoluteRect());
    table_rect_ = ToSkRect(table_ptr->AbsoluteRect());
    split_rect_ = ToSkRect(split_ptr->AbsoluteRect());
    inspector_rect_ = ToSkRect(inspector_ptr->AbsoluteRect());

    const SkRect tab_bar_rect =
        SkRect::MakeXYWH(inspector_rect_.left(), inspector_rect_.top(), inspector_rect_.width(), 32.0F);
    tab_indicator_x_.Snap(
        TabBarActiveIndicatorX(tab_bar_rect, 4U, static_cast<std::size_t>(inspector_tab_))
    );
    sidebar_pill_y_.Snap(
        sidebar_rect_.top() + 8.0F + static_cast<float>(active_filter_) * 36.0F
    );
}

void HarbourApp::OnWakeFromSession() {
    if (!session_) {
        return;
    }
    snapshot_ = session_->GetSnapshot();
    if (snapshot_) {
        for (const auto& t : snapshot_->torrents) {
            const auto it = prev_states_.find(t.id);
            if (it != prev_states_.end() && it->second == TorrentState::Downloading &&
                t.state == TorrentState::Seeding) {
                window_.ShowTrayBalloon(L"Download Complete", ToWide(t.name));
            }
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

    const auto now = std::chrono::steady_clock::now();
    UpdateAnimationTargets();
    const float dt = window_.IsAnimationActive()
                         ? std::chrono::duration<float>(now - last_anim_time_).count()
                         : 0.016F;
    last_anim_time_ = now;
    const bool anim_active = StepAnimations(dt);

    canvas->save();
    canvas->scale(dpi, dpi);
    canvas->clear(ToSkColor(palette_.bg_canvas));

    const SessionSnapshot empty_snap;
    const SessionSnapshot& snap = snapshot_ ? *snapshot_ : empty_snap;

    DrawToolbar(canvas, toolbar_rect_);
    DrawSidebar(canvas, sidebar_rect_, snap.torrents);

    const auto rows = FilteredAndSortedRows(snap);
    DrawTorrentTable(canvas, table_rect_, rows);

    DrawSplitHandle(
        canvas, split_rect_, split_.dragging || split_rect_.contains(mouse_x_, mouse_y_), palette_
    );
    DrawInspector(canvas, inspector_rect_, PrimarySelectedTorrent(snap));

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
    } else if (hovered_toolbar_idx_.has_value() &&
               *hovered_toolbar_idx_ < toolbar_buttons_.size() &&
               (now - toolbar_hover_since_) >= std::chrono::milliseconds(400)) {
        tooltip_fade_.SetTarget(1.0F);
        const auto& hovered_btn = toolbar_buttons_[*hovered_toolbar_idx_];
        DrawTooltip(
            canvas,
            hovered_btn.rect,
            logical_w,
            hovered_btn.tooltip,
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

void HarbourApp::DrawToolbar(SkCanvas* canvas, SkRect area) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.left(), area.bottom() - 1.0F, area.right(), area.bottom() - 1.0F, sep);

    const bool has_sel = !selected_ids_.empty();
    toolbar_buttons_ = {
        {IconId::FilePlus, "Add Torrent (Ctrl+O)", 0, {}, true, true},
        {IconId::Magnet, "Add Magnet (Ctrl+M)", 0, {}, false, true},
        {IconId::Play, "Resume", 1, {}, false, has_sel},
        {IconId::Pause, "Pause", 1, {}, false, has_sel},
        {IconId::Trash, "Remove (Del)", 1, {}, false, has_sel},
        {IconId::Settings, "Settings", 2, {}, false, true},
    };

    float x = area.left() + 12.0F;
    const float btn_y = area.top() + 8.0F;
    constexpr float kBtnSize = 32.0F;
    std::uint8_t prev_group = 0;
    for (std::size_t i = 0; i < toolbar_buttons_.size(); ++i) {
        auto& btn = toolbar_buttons_[i];
        if (i > 0 && btn.group != prev_group) {
            x += 4.0F;
            SkPaint div;
            div.setColor(ToSkColor(palette_.border_subtle));
            canvas->drawLine(x, area.top() + 14.0F, x, area.bottom() - 14.0F, div);
            x += 8.0F;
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
            toolbar_hover_anim_[i].current
        );
        x += kBtnSize + 4.0F;
    }

    const SessionSnapshot empty_snap;
    const SessionSnapshot& snap = snapshot_ ? *snapshot_ : empty_snap;
    const std::string dl_str =
        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, snap.total_download_bps)));
    const std::string ul_str =
        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, snap.total_upload_bps)));
    const std::string dht_str = std::to_string(snap.dht_nodes);

    const float dl_w = font_small_.measureText(dl_str.data(), dl_str.size(), SkTextEncoding::kUTF8);
    const float ul_w = font_small_.measureText(ul_str.data(), ul_str.size(), SkTextEncoding::kUTF8);
    const float dht_w = font_small_.measureText(dht_str.data(), dht_str.size(), SkTextEncoding::kUTF8);

    constexpr float kIconSz = 16.0F;
    constexpr float kIconGap = 4.0F;
    constexpr float kItemGap = 16.0F;
    const float total_stats_w =
        (kIconSz + kIconGap + dl_w) + kItemGap +
        (kIconSz + kIconGap + ul_w) + kItemGap +
        (kIconSz + kIconGap + dht_w);

    float sx = area.right() - 16.0F - total_stats_w;
    const float icon_y = area.centerY() - kIconSz * 0.5F;

    auto draw_stat = [&](IconId icon, std::string_view text, float text_w) {
        DrawIcon(canvas, icon, SkRect::MakeXYWH(sx, icon_y, kIconSz, kIconSz), palette_.text_secondary, 1.75F);
        sx += kIconSz + kIconGap;
        DrawTextBox(
            canvas,
            text,
            font_small_,
            palette_.text_secondary,
            SkRect::MakeXYWH(sx, btn_y, text_w + 4.0F, kBtnSize),
            TextAlign::Left,
            false
        );
        sx += text_w + kItemGap;
    };

    if (sx > x + 120.0F) {
        draw_stat(IconId::ArrowDown, dl_str, dl_w);
        draw_stat(IconId::ArrowUp, ul_str, ul_w);
        draw_stat(IconId::Network, dht_str, dht_w);
    }

    const float stats_left = area.right() - 16.0F - total_stats_w;
    const float search_w = std::clamp(stats_left - x - 16.0F, 0.0F, 264.0F);
    if (search_w >= 112.0F) {
        search_rect_ = SkRect::MakeXYWH(x + 8.0F, btn_y, search_w, 32.0F);
        DrawSearchInput(
            canvas, search_rect_, search_input_, font_body_, palette_, cursor_visible_, true
        );
    } else {
        search_rect_ = SkRect::MakeEmpty();
    }
}

void HarbourApp::DrawSidebar(
    SkCanvas* canvas,
    SkRect area,
    const std::vector<TorrentSnapshot>& all
) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.right() - 1.0F, area.top(), area.right() - 1.0F, area.bottom(), sep);

    std::array<std::size_t, 7> counts{};
    counts[0] = all.size();
    for (const auto& t : all) {
        if (t.state == TorrentState::Downloading || t.state == TorrentState::FetchingMetadata ||
            t.state == TorrentState::Checking) {
            ++counts[1];
        }
        if (t.state == TorrentState::Seeding) {
            ++counts[2];
        }
        if (t.progress >= 0.9999 && t.wanted_bytes > 0) {
            ++counts[3];
        }
        if (t.state == TorrentState::Paused) {
            ++counts[4];
        }
        if (t.download_bps > 1.0 || t.upload_bps > 1.0) {
            ++counts[5];
        }
        if (t.state == TorrentState::Error) {
            ++counts[6];
        }
    }

    static constexpr std::array<std::string_view, 7> kNames{
        "All", "Downloading", "Seeding", "Completed", "Paused", "Active", "Error"
    };
    static constexpr std::array<IconId, 7> kIcons{
        IconId::Layers,
        IconId::ArrowDown,
        IconId::ArrowUp,
        IconId::CheckCircle,
        IconId::PauseCircle,
        IconId::Activity,
        IconId::AlertTriangle,
    };

    sidebar_item_rects_.clear();
    const float target_pill_y =
        area.top() + 8.0F + static_cast<float>(active_filter_) * 36.0F;
    sidebar_pill_y_.SetTarget(target_pill_y);

    float y = area.top() + 8.0F;
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        const SkRect item = SkRect::MakeXYWH(area.left() + 8.0F, y, area.width() - 16.0F, 32.0F);
        sidebar_item_rects_.push_back(item);
        const bool selected = (static_cast<std::size_t>(active_filter_) == i);
        const bool hovered = item.contains(mouse_x_, mouse_y_);
        sidebar_hover_anim_[i].SetTarget((hovered && !selected) ? 1.0F : 0.0F);
        if (sidebar_hover_anim_[i].current > 0.01F) {
            SkPaint hover_fill;
            hover_fill.setAntiAlias(true);
            hover_fill.setColor(ToSkColor(
                palette_.bg_elevated, static_cast<std::uint8_t>(sidebar_hover_anim_[i].current * 255.0F)
            ));
            canvas->drawRRect(SkRRect::MakeRectXY(item, 6.0F, 6.0F), hover_fill);
        }
        y += 36.0F;
    }

    const SkRect active_pill =
        SkRect::MakeXYWH(area.left() + 8.0F, sidebar_pill_y_.current, area.width() - 16.0F, 32.0F);
    SkPaint sel_fill;
    sel_fill.setAntiAlias(true);
    sel_fill.setColor(ToSkColor(palette_.bg_selected));
    canvas->drawRRect(SkRRect::MakeRectXY(active_pill, 6.0F, 6.0F), sel_fill);

    for (std::size_t i = 0; i < kNames.size(); ++i) {
        const SkRect& item = sidebar_item_rects_[i];
        const bool selected = (static_cast<std::size_t>(active_filter_) == i);
        const ColorRgba icon_color = selected ? palette_.text_primary : palette_.text_secondary;
        DrawIcon(
            canvas,
            kIcons[i],
            SkRect::MakeXYWH(item.left() + 8.0F, item.centerY() - 8.0F, 16.0F, 16.0F),
            icon_color,
            1.75F
        );

        const SkRect label_rect =
            SkRect::MakeLTRB(item.left() + 32.0F, item.top(), item.right() - 36.0F, item.bottom());
        DrawTextBox(
            canvas,
            kNames[i],
            font_body_,
            selected ? palette_.text_primary : palette_.text_secondary,
            label_rect,
            TextAlign::Left,
            true
        );

        const std::string count_str = std::to_string(counts[i]);
        const SkRect count_rect =
            SkRect::MakeLTRB(item.right() - 36.0F, item.top(), item.right() - 8.0F, item.bottom());
        DrawTextBox(canvas, count_str, font_small_, palette_.text_secondary, count_rect, TextAlign::Right, false);
    }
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

    static constexpr std::array<std::string_view, 9> kCols{
        "Name", "Size", "Progress", "Status", "Down", "Up", "ETA", "Peers", "Ratio"
    };
    const auto fitted = ComputeTableColumnWidths(
        std::max(0.0F, area.width() - 16.0F), custom_col_widths_, visible_cols_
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

    float cx = area.left() + 8.0F;
    for (std::size_t c = 0; c < kCols.size(); ++c) {
        if (col_widths_[c] <= 0.0F) {
            continue;
        }
        const bool is_sorted = (sort_column_ == c);
        const float cell_w = std::max(0.0F, col_widths_[c] - 12.0F);
        const SkRect cell = SkRect::MakeXYWH(cx + 4.0F, header_rect.top(), cell_w, kTableHeaderH);
        const ColorRgba label_color =
            is_sorted ? palette_.text_primary : palette_.text_secondary;
        if (is_sorted && cell_w >= 28.0F) {
            constexpr float kIconSize = 12.0F;
            constexpr float kIconGap = 5.0F;
            const float label_w = font_header_.measureText(
                kCols[c].data(), kCols[c].size(), SkTextEncoding::kUTF8
            );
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
            const float icon_x = std::min(cell.right() - kIconSize, cell.left() + label_w + kIconGap);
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
                1.75F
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
        cx += col_widths_[c];
        if (last_visible_col.has_value() && c != *last_visible_col) {
            col_dividers.push_back(cx - 4.0F);
        }
    }

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    for (float div_x : col_dividers) {
        canvas->drawLine(div_x, header_rect.top(), div_x, header_rect.bottom(), sep);
    }
    canvas->drawLine(area.left(), header_rect.bottom(), area.right(), header_rect.bottom(), sep);

    const SkRect body_rect =
        SkRect::MakeLTRB(area.left(), header_rect.bottom(), area.right(), area.bottom());
    table_scroll_.SetBounds(static_cast<float>(rows.size()) * kTableRowH, body_rect.height());

    if (rows.empty()) {
        DrawTextBox(
            canvas,
            "Drop a .torrent file or press Ctrl+O",
            font_body_,
            palette_.text_secondary,
            body_rect,
            TextAlign::Center,
            true
        );
        return;
    }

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

        if (is_selected || is_hovered || (idx % 2U == 1U)) {
            SkPaint rbg;
            if (is_selected) {
                rbg.setColor(ToSkColor(palette_.bg_selected));
            } else if (is_hovered) {
                rbg.setColor(ToSkColor(palette_.bg_elevated));
            } else {
                rbg.setColor(ToSkColor(palette_.bg_surface, 90));
            }
            canvas->drawRect(row_rect, rbg);
        }

        const ColorRgba accent = StateAccentColor(t->state, palette_);
        float x = area.left() + 8.0F;
        auto cell_at = [&](std::size_t c) {
            if (col_widths_[c] <= 0.0F) {
                return SkRect::MakeEmpty();
            }
            const SkRect r =
                SkRect::MakeXYWH(x + 4.0F, ry, std::max(0.0F, col_widths_[c] - 12.0F), kTableRowH);
            x += col_widths_[c];
            return r;
        };

        DrawTextBox(canvas, t->name, font_body_, palette_.text_primary, cell_at(0), TextAlign::Left, true);
        DrawTextBox(
            canvas, FormatBytes(t->wanted_bytes > 0 ? t->wanted_bytes : t->total_bytes), font_body_,
            palette_.text_secondary, cell_at(1), TextAlign::Right, true
        );
        DrawProgressBar(canvas, cell_at(2), t->progress, accent, font_small_, palette_, true);
        DrawTextBox(
            canvas, TorrentStateText(t->state), font_body_, accent, cell_at(3), TextAlign::Left, true
        );
        DrawTextBox(
            canvas,
            FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->download_bps))),
            font_body_,
            palette_.text_primary,
            cell_at(4),
            TextAlign::Right,
            true
        );
        DrawTextBox(
            canvas,
            FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->upload_bps))),
            font_body_,
            palette_.text_secondary,
            cell_at(5),
            TextAlign::Right,
            true
        );
        const std::uint64_t eta = t->eta_seconds > 0 ? static_cast<std::uint64_t>(t->eta_seconds) : 0ULL;
        DrawTextBox(
            canvas, FormatEta(eta), font_body_, palette_.text_secondary, cell_at(6), TextAlign::Right, true
        );

        const std::string peers_str =
            std::to_string(t->connected_seeds) + " / " + std::to_string(t->connected_peers);
        DrawTextBox(
            canvas, peers_str, font_body_, palette_.text_secondary, cell_at(7), TextAlign::Right, true
        );

        const double ratio =
            t->verified_bytes > 0
                ? static_cast<double>(t->uploaded_bytes) / static_cast<double>(t->verified_bytes)
                : 0.0;
        char ratio_buf[24]{};
        std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f", ratio);
        DrawTextBox(
            canvas, ratio_buf, font_body_, palette_.text_secondary, cell_at(8), TextAlign::Right, true
        );

        SkPaint row_div;
        row_div.setColor(ToSkColor(palette_.border_subtle, 90));
        canvas->drawLine(
            body_rect.left(), row_rect.bottom(), body_rect.right(), row_rect.bottom(), row_div
        );
    }

    SkPaint col_div;
    col_div.setColor(ToSkColor(palette_.border_subtle, 75));
    for (float div_x : col_dividers) {
        canvas->drawLine(div_x, body_rect.top(), div_x, body_rect.bottom(), col_div);
    }

    if (table_scroll_.MaxScroll() > 0.0F) {
        const UiRect track{body_rect.right() - 8.0F, body_rect.top() + 2.0F, 6.0F, body_rect.height() - 4.0F};
        const UiRect thumb = table_scroll_.ScrollbarThumbRect(track);
        SkPaint tp;
        tp.setAntiAlias(true);
        tp.setColor(ToSkColor(palette_.text_secondary, 120));
        canvas->drawRRect(SkRRect::MakeRectXY(ToSkRect(thumb), 3.0F, 3.0F), tp);
    }
    canvas->restore();
}

void HarbourApp::DrawInspector(
    SkCanvas* canvas,
    SkRect area,
    const TorrentSnapshot* selected
) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    constexpr float kTabH = 32.0F;
    inspector_tab_bar_rect_ = SkRect::MakeXYWH(area.left(), area.top(), area.width(), kTabH);
    static constexpr std::array<std::string_view, 4> kTabs{"General", "Trackers", "Peers", "Files"};

    const std::optional<std::size_t> hovered_tab =
        HitTestTabBar(inspector_tab_bar_rect_, kTabs.size(), mouse_x_, mouse_y_);
    tab_indicator_x_.SetTarget(TabBarActiveIndicatorX(
        inspector_tab_bar_rect_, kTabs.size(), static_cast<std::size_t>(inspector_tab_)
    ));
    std::array<float, 4> tab_hover_alphas{};
    for (std::size_t i = 0; i < 4U; ++i) {
        const bool active = (i == static_cast<std::size_t>(inspector_tab_));
        const bool hov = (hovered_tab.has_value() && *hovered_tab == i);
        tab_hover_anim_[i].SetTarget((hov && !active) ? 1.0F : 0.0F);
        tab_hover_alphas[i] = tab_hover_anim_[i].current;
    }
    DrawTabBar(
        canvas,
        inspector_tab_bar_rect_,
        kTabs,
        static_cast<std::size_t>(inspector_tab_),
        hovered_tab,
        font_body_,
        palette_,
        tab_indicator_x_.current,
        tab_hover_alphas
    );

    const SkRect body = SkRect::MakeLTRB(
        area.left() + 16.0F, inspector_tab_bar_rect_.bottom() + 12.0F, area.right() - 16.0F, area.bottom() - 12.0F
    );
    if (body.height() <= 16.0F) {
        return;
    }

    if (selected == nullptr) {
        DrawTextBox(
            canvas,
            "Select a torrent",
            font_body_,
            palette_.text_secondary,
            body,
            TextAlign::Center,
            true
        );
        return;
    }

    file_checkbox_rects_.clear();
    file_priority_rects_.clear();
    inspector_seq_checkbox_rect_ = SkRect::MakeEmpty();

    if (inspector_tab_ == InspectorTab::General) {
        const float left_w = std::max(260.0F, body.width() * 0.48F);
        const SkRect left = SkRect::MakeXYWH(body.left(), body.top(), left_w - 16.0F, body.height());
        const SkRect right =
            SkRect::MakeLTRB(body.left() + left_w, body.top(), body.right(), body.bottom());

        constexpr float kLabelW = 84.0F;
        auto draw_kv = [&](float row_y, std::string_view key, std::string_view val, ColorRgba val_color) {
            DrawTextBox(
                canvas,
                key,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(left.left(), row_y, kLabelW, 20.0F)
            );
            DrawTextBox(
                canvas,
                val,
                font_small_,
                val_color,
                SkRect::MakeLTRB(left.left() + kLabelW, row_y, left.right(), row_y + 20.0F)
            );
        };

        float y = left.top();
        draw_kv(y, "Info hash", selected->info_hash_hex, palette_.text_primary);
        y += 20.0F;
        draw_kv(y, "Save folder", selected->save_path, palette_.text_primary);
        y += 20.0F;
        const std::string transfer_line = FormatBytes(selected->verified_bytes) + " / " +
            FormatBytes(selected->wanted_bytes) + " (" +
            std::to_string(selected->piece_count) + " x " + FormatBytes(selected->piece_length) + ")";
        draw_kv(y, "Progress", transfer_line, palette_.text_primary);
        y += 20.0F;
        if (!selected->error_message.empty()) {
            draw_kv(y, "Error", selected->error_message, palette_.status_error);
            y += 20.0F;
        }
        y += 4.0F;
        inspector_seq_checkbox_rect_ = SkRect::MakeXYWH(left.left(), y, 168.0F, 24.0F);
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
        y += 28.0F;
        if (left.bottom() - y >= 20.0F) {
            DrawPieceHeatmap(
                canvas,
                SkRect::MakeLTRB(left.left(), y, left.right(), std::min(left.bottom(), y + 28.0F)),
                selected->have_pieces,
                selected->piece_availability,
                palette_
            );
        }

        const auto chart_it = torrent_charts_.find(selected->id);
        const SpeedChart& chart =
            chart_it != torrent_charts_.end() ? chart_it->second : empty_chart_;
        chart.Draw(canvas, right, font_small_, palette_);
        return;
    }

    constexpr float kSubHdrH = 24.0F;
    const SkRect sub_hdr = SkRect::MakeXYWH(body.left(), body.top(), body.width(), kSubHdrH);
    SkPaint hdr_sep;
    hdr_sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(sub_hdr.left(), sub_hdr.bottom(), sub_hdr.right(), sub_hdr.bottom(), hdr_sep);

    const SkRect list_body =
        SkRect::MakeLTRB(body.left(), sub_hdr.bottom() + 4.0F, body.right(), body.bottom());
    if (list_body.height() <= 8.0F) {
        return;
    }

    canvas->save();
    canvas->clipRect(list_body);
    constexpr float kRowH = 28.0F;

    if (inspector_tab_ == InspectorTab::Trackers) {
        DrawTextBox(canvas, "URL", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left(), sub_hdr.top(), sub_hdr.width() * 0.56F, kSubHdrH));
        DrawTextBox(canvas, "Status", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.58F, sub_hdr.top(), sub_hdr.width() * 0.26F, kSubHdrH));
        DrawTextBox(canvas, "Seeds / Peers", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.85F, sub_hdr.top(), sub_hdr.width() * 0.15F, kSubHdrH), TextAlign::Right);

        inspector_scroll_.SetBounds(static_cast<float>(selected->trackers.size()) * kRowH, list_body.height());
        const auto vis = ComputeVisibleRows(
            selected->trackers.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& tr = selected->trackers[i];
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            DrawTextBox(
                canvas,
                tr.url,
                font_body_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left(), y, list_body.width() * 0.56F, kRowH)
            );
            DrawTextBox(
                canvas,
                tr.status,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.58F, y, list_body.width() * 0.26F, kRowH)
            );
            const std::string counts =
                std::to_string(tr.seeders) + " / " + std::to_string(tr.leechers);
            DrawTextBox(
                canvas,
                counts,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.85F, y, list_body.width() * 0.15F, kRowH),
                TextAlign::Right
            );
        }
    } else if (inspector_tab_ == InspectorTab::Peers) {
        DrawTextBox(canvas, "Address", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left(), sub_hdr.top(), sub_hdr.width() * 0.24F, kSubHdrH));
        DrawTextBox(canvas, "Client", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.26F, sub_hdr.top(), sub_hdr.width() * 0.28F, kSubHdrH));
        DrawTextBox(canvas, "Down", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.56F, sub_hdr.top(), sub_hdr.width() * 0.15F, kSubHdrH), TextAlign::Right);
        DrawTextBox(canvas, "Up", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.72F, sub_hdr.top(), sub_hdr.width() * 0.15F, kSubHdrH), TextAlign::Right);
        DrawTextBox(canvas, "Done", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.89F, sub_hdr.top(), sub_hdr.width() * 0.11F, kSubHdrH), TextAlign::Right);

        inspector_scroll_.SetBounds(static_cast<float>(selected->peers.size()) * kRowH, list_body.height());
        const auto vis = ComputeVisibleRows(
            selected->peers.size(), kRowH, inspector_scroll_.offset_y, list_body.height()
        );
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& p = selected->peers[i];
            const float y = list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            DrawTextBox(
                canvas,
                p.address,
                font_body_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left(), y, list_body.width() * 0.24F, kRowH)
            );
            DrawTextBox(
                canvas,
                p.client + (p.encrypted ? " (MSE)" : ""),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.26F, y, list_body.width() * 0.28F, kRowH)
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.download_bps))),
                font_small_,
                palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.56F, y, list_body.width() * 0.15F, kRowH),
                TextAlign::Right
            );
            DrawTextBox(
                canvas,
                FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.upload_bps))),
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.72F, y, list_body.width() * 0.15F, kRowH),
                TextAlign::Right
            );
            char pct[16]{};
            std::snprintf(pct, sizeof(pct), "%.0f%%", p.progress * 100.0);
            DrawTextBox(
                canvas,
                pct,
                font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.89F, y, list_body.width() * 0.11F, kRowH),
                TextAlign::Right
            );
        }
    } else if (inspector_tab_ == InspectorTab::Files) {
        DrawTextBox(canvas, "File", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left(), sub_hdr.top(), sub_hdr.width() * 0.52F, kSubHdrH));
        DrawTextBox(canvas, "Size", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.54F, sub_hdr.top(), sub_hdr.width() * 0.14F, kSubHdrH), TextAlign::Right);
        DrawTextBox(canvas, "Progress", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.70F, sub_hdr.top(), sub_hdr.width() * 0.16F, kSubHdrH));
        DrawTextBox(canvas, "Priority", font_small_, palette_.text_secondary, SkRect::MakeXYWH(sub_hdr.right() - 72.0F, sub_hdr.top(), 72.0F, kSubHdrH), TextAlign::Center);

        inspector_scroll_.SetBounds(static_cast<float>(selected->files.size()) * kRowH, list_body.height());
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
            const SkRect cb = SkRect::MakeXYWH(list_body.left(), y, list_body.width() * 0.52F, kRowH);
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
                TextAlign::Right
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
                SkRect::MakeXYWH(list_body.right() - 72.0F, y + 2.0F, 72.0F, kRowH - 4.0F);
            file_priority_rects_[i] = pri_rect;
            DrawToolbarButton(
                canvas,
                pri_rect,
                PriorityText(f.priority),
                font_small_,
                palette_,
                pri_rect.contains(mouse_x_, mouse_y_),
                false,
                true
            );
        }
    }
    canvas->restore();
}

void HarbourApp::OnMouseMove(float phys_x, float phys_y) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    mouse_x_ = phys_x / dpi;
    mouse_y_ = phys_y / dpi;

    if (resizing_col_.has_value()) {
        std::array<float, 9> current{};
        for (std::size_t i = 0; i < 9U && i < col_widths_.size(); ++i) {
            current[i] = col_widths_[i];
        }
        const float delta = mouse_x_ - resize_start_x_;
        ResizeTableColumn(
            custom_col_widths_,
            current,
            *resizing_col_,
            resize_start_width_ + delta,
            std::max(0.0F, table_rect_.width() - 16.0F)
        );
        window_.SetCursorShape(CursorShape::SizeWE);
        window_.RequestRedraw();
        return;
    }

    if (split_.dragging) {
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        split_.UpdateDrag(mouse_y_, logical_h - toolbar_rect_.height());
        RebuildLayout();
    }

    if (split_.dragging || split_rect_.contains(mouse_x_, mouse_y_)) {
        window_.SetCursorShape(CursorShape::SizeNS);
    } else if (table_rect_.contains(mouse_x_, mouse_y_) &&
               mouse_y_ < table_rect_.top() + kTableHeaderH &&
               HitTestColumnDivider(mouse_x_ - (table_rect_.left() + 4.0F), col_widths_).has_value()) {
        window_.SetCursorShape(CursorShape::SizeWE);
    } else {
        window_.SetCursorShape(CursorShape::Arrow);
    }

    std::optional<std::size_t> new_hover;
    if (!context_menu_open_) {
        for (std::size_t i = 0; i < toolbar_buttons_.size(); ++i) {
            if (toolbar_buttons_[i].rect.contains(mouse_x_, mouse_y_)) {
                new_hover = i;
                break;
            }
        }
    }
    if (new_hover != hovered_toolbar_idx_) {
        hovered_toolbar_idx_ = new_hover;
        if (hovered_toolbar_idx_.has_value()) {
            toolbar_hover_since_ = std::chrono::steady_clock::now();
            window_.ScheduleHoverTimer(410);
        } else {
            window_.CancelHoverTimer();
        }
    }
    window_.RequestRedraw();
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

    if (context_menu_open_) {
        for (auto& item : context_menu_items_) {
            if (!item.is_separator && item.rect.contains(x, y)) {
                ExecuteContextAction(item.action);
                if (item.action >= 101 && item.action <= 108) {
                    item.checked = visible_cols_[static_cast<std::size_t>(item.action - 100)];
                    item.check_anim.SetTarget(item.checked ? 1.0F : 0.0F);
                } else {
                    context_menu_open_ = false;
                }
                window_.RequestRedraw();
                return;
            }
        }
        context_menu_open_ = false;
        window_.RequestRedraw();
        if (btn == MouseButton::Left) {
            return;
        }
    }

    if (btn == MouseButton::Left && split_rect_.contains(x, y)) {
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
                    if (auto path = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
                        OpenTorrentFromPath(*path);
                    }
                } else if (i == 1) {
                    const std::string clip = Win32Window::GetClipboardText(window_.Hwnd());
                    const std::string prefill = clip.starts_with("magnet:") ? clip : std::string{};
                    OpenMagnetWindow(prefill);
                } else if (i == 2) {
                    ResumeSelected();
                } else if (i == 3) {
                    PauseSelected();
                } else if (i == 4) {
                    OpenRemoveWindow(false);
                } else if (i == 5) {
                    OpenSettingsWindow();
                }
                window_.RequestRedraw();
                return;
            }
        }

        for (std::size_t i = 0; i < sidebar_item_rects_.size(); ++i) {
            if (sidebar_item_rects_[i].contains(x, y)) {
                active_filter_ = static_cast<SidebarFilter>(i);
                table_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
        }

        if (auto idx = HitTestTabBar(inspector_tab_bar_rect_, 4U, x, y)) {
            inspector_tab_ = static_cast<InspectorTab>(*idx);
            inspector_scroll_.offset_y = 0.0F;
            window_.RequestRedraw();
            return;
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

    if (btn == MouseButton::Left && inspector_rect_.contains(x, y)) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(snap); sel != nullptr) {
            if (inspector_tab_ == InspectorTab::General &&
                inspector_seq_checkbox_rect_.contains(x, y)) {
                session_->SetSequential(sel->id, !sel->sequential);
                window_.RequestRedraw();
                return;
            }
            if (inspector_tab_ == InspectorTab::Files) {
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
                        if (updated[i] == FilePriority::Skip) {
                            updated[i] = FilePriority::Normal;
                        } else if (updated[i] == FilePriority::Normal) {
                            updated[i] = FilePriority::High;
                        } else if (updated[i] == FilePriority::High) {
                            updated[i] = FilePriority::Low;
                        } else {
                            updated[i] = FilePriority::Skip;
                        }
                        session_->SetFilePriorities(sel->id, std::move(updated));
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
    } else if (inspector_rect_.contains(mouse_x_, mouse_y_)) {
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
    add_dialog_.OpenTorrent(path, std::move(*meta), session_->CurrentSettings().download_dir);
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
        if (add_dialog_.OnMouseMove(px / dpi, py / dpi)) {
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

void HarbourApp::OpenMagnetWindow(std::string initial_text) {
    if (!session_) {
        return;
    }
    CloseSecondaryHost(add_host_);
    add_dialog_.OpenMagnet(session_->CurrentSettings().download_dir, std::move(initial_text));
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
        if (add_dialog_.OnMouseMove(px / dpi, py / dpi)) {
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
    cur.dark_theme = dark_theme_;
    pre_settings_dark_theme_ = dark_theme_;
    settings_dialog_.Open(cur);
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
        if (settings_dialog_.OnMouseMove(px / dpi, py / dpi)) {
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
        const bool was_dark = settings_dialog_.DraftDarkTheme();
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(settings_host_.window.Hwnd());
        };
        settings_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        const bool saved = ApplyPendingDialogSubmissions();
        if (!settings_dialog_.IsOpen()) {
            if (!saved) {
                ApplyTheme(pre_settings_dark_theme_);
            }
            CloseSecondaryHost(settings_host_);
            window_.RequestRedraw();
        } else {
            if (settings_dialog_.DraftDarkTheme() != was_dark) {
                ApplyTheme(settings_dialog_.DraftDarkTheme());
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
                    ApplyTheme(pre_settings_dark_theme_);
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
        ApplyTheme(pre_settings_dark_theme_);
        CloseSecondaryHost(settings_host_);
        return true;
    };
    cb.on_destroyed = [this]() { settings_host_.active = false; };

    if (EnsureSecondaryHost(settings_host_, L"Settings", 544, 384, std::move(cb), false)) {
        RenderSettingsWindow();
    }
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
    sidebar_pill_y_.SetTarget(
        sidebar_rect_.top() + 8.0F + static_cast<float>(active_filter_) * 36.0F
    );

    const std::optional<std::size_t> hovered_tab =
        HitTestTabBar(inspector_tab_bar_rect_, 4U, mouse_x_, mouse_y_);
    tab_indicator_x_.SetTarget(TabBarActiveIndicatorX(
        inspector_tab_bar_rect_, 4U, static_cast<std::size_t>(inspector_tab_)
    ));
    for (std::size_t i = 0; i < 4U; ++i) {
        const bool active = (i == static_cast<std::size_t>(inspector_tab_));
        const bool hov = (hovered_tab.has_value() && *hovered_tab == i);
        const bool target_on = hov && !active;
        tab_hover_anim_[i].lambda =
            target_on ? AnimTiming::kHoverInLambda : AnimTiming::kFastLambda;
        tab_hover_anim_[i].SetTarget(target_on ? 1.0F : 0.0F);
    }

    if (context_menu_open_) {
        context_menu_reveal_.SetTarget(1.0F);
    }
    if (!context_menu_open_ && hovered_toolbar_idx_.has_value() &&
        *hovered_toolbar_idx_ < toolbar_buttons_.size() &&
        (now - toolbar_hover_since_) >= std::chrono::milliseconds(400)) {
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
}

void HarbourApp::ResetCursorBlink() noexcept {
    cursor_visible_ = true;
    window_.ResetCursorTimer(700);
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
        if (remove_dialog_.OnMouseMove(px / dpi, py / dpi)) {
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

    if (EnsureSecondaryHost(remove_host_, L"Remove Torrent", 420, 148, std::move(cb), false)) {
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
    static constexpr std::array<std::string_view, 8> kColNames{
        "Size", "Progress", "Status", "Down", "Up", "ETA", "Peers", "Ratio"
    };
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_.clear();
    for (std::size_t i = 0; i < kColNames.size(); ++i) {
        const std::size_t col = i + 1U;
        context_menu_items_.push_back(ContextMenuItem::Check(
            std::string(kColNames[i]), static_cast<int>(100U + col), visible_cols_[col]
        ));
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(
        ContextMenuItem::Action("Reset Column Widths", 109, IconId::Refresh)
    );
    LayoutContextMenu(
        context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h, font_body_, 196.0F
    );
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OpenRowContextMenu(float x, float y) {
    const bool is_seq =
        snapshot_ && PrimarySelectedTorrent(*snapshot_) != nullptr &&
        PrimarySelectedTorrent(*snapshot_)->sequential;
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_ = {
        ContextMenuItem::Action("Resume", 1, IconId::Play),
        ContextMenuItem::Action("Pause", 2, IconId::Pause),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Force Recheck", 3, IconId::Refresh),
        ContextMenuItem::Action("Force Reannounce", 4, IconId::Activity),
        ContextMenuItem::Check("Sequential order", 5, is_seq),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Move Storage...", 6, IconId::Folder),
        ContextMenuItem::Action("Open Save Folder", 7, IconId::Folder),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Copy Magnet Link", 8, IconId::Magnet),
        ContextMenuItem::Action("Copy Info Hash", 9, IconId::Copy),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Remove...", 10, IconId::Trash),
        ContextMenuItem::Action("Remove + Delete Data...", 11, IconId::Trash, true),
    };
    LayoutContextMenu(
        context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h, font_body_, 216.0F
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
    state.sort_column = sort_column_;
    state.sort_ascending = sort_ascending_;
    state.custom_col_widths = custom_col_widths_;
    state.visible_cols = visible_cols_;
    state.visible_cols[0] = true;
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
    } else if (action >= 101 && action <= 108) {
        const auto col = static_cast<std::size_t>(action - 100);
        visible_cols_[col] = !visible_cols_[col];
    } else if (action == 109) {
        custom_col_widths_.fill(0.0F);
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
                    t.state == TorrentState::FetchingMetadata ||
                    t.state == TorrentState::Checking);
            break;
        case SidebarFilter::Seeding:
            keep = (t.state == TorrentState::Seeding);
            break;
        case SidebarFilter::Completed:
            keep = (t.progress >= 0.9999 && t.wanted_bytes > 0);
            break;
        case SidebarFilter::Paused:
            keep = (t.state == TorrentState::Paused);
            break;
        case SidebarFilter::Active:
            keep = (t.download_bps > 1.0 || t.upload_bps > 1.0);
            break;
        case SidebarFilter::Error:
            keep = (t.state == TorrentState::Error);
            break;
        }
        if (!keep) {
            continue;
        }
        if (!search_input_.text.empty() && !ContainsCaseInsensitive(t.name, search_input_.text)) {
            continue;
        }
        out.push_back(&t);
    }

    std::sort(out.begin(), out.end(), [this](const TorrentSnapshot* a, const TorrentSnapshot* b) {
        int cmp = 0;
        switch (sort_column_) {
        case 0:
            cmp = a->name.compare(b->name);
            break;
        case 1:
            cmp = (a->wanted_bytes < b->wanted_bytes) ? -1 : (a->wanted_bytes > b->wanted_bytes ? 1 : 0);
            break;
        case 2:
            cmp = (a->progress < b->progress) ? -1 : (a->progress > b->progress ? 1 : 0);
            break;
        case 3:
            cmp = (static_cast<int>(a->state) < static_cast<int>(b->state))
                ? -1
                : (static_cast<int>(a->state) > static_cast<int>(b->state) ? 1 : 0);
            break;
        case 4:
            cmp = (a->download_bps < b->download_bps) ? -1 : (a->download_bps > b->download_bps ? 1 : 0);
            break;
        case 5:
            cmp = (a->upload_bps < b->upload_bps) ? -1 : (a->upload_bps > b->upload_bps ? 1 : 0);
            break;
        case 6:
            cmp = (a->eta_seconds < b->eta_seconds) ? -1 : (a->eta_seconds > b->eta_seconds ? 1 : 0);
            break;
        case 7:
            cmp = (a->connected_peers < b->connected_peers)
                ? -1
                : (a->connected_peers > b->connected_peers ? 1 : 0);
            break;
        default:
            cmp = (a->uploaded_bytes < b->uploaded_bytes)
                ? -1
                : (a->uploaded_bytes > b->uploaded_bytes ? 1 : 0);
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
            if (auto res = session_->AddMagnet(sub->magnet_uri, sub->save_dir)) {
                selected_ids_.clear();
                selected_ids_.insert(*res);
            }
        } else {
            if (auto res = session_->AddTorrentFile(sub->torrent_path, sub->save_dir, sub->priorities)) {
                selected_ids_.clear();
                selected_ids_.insert(*res);
            }
        }
    }
    if (auto cfg = settings_dialog_.TakeSavedSettings()) {
        ApplyTheme(cfg->dark_theme);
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
