#include "ui/app.hpp"
#include "ui/app_helpers.hpp"

#include "core/version.hpp"
#include "platform/crash_handler.hpp"
#include "platform/file.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkTypeface.h"

#include <algorithm>
#include <array>
#include <ctime>
#include <format>
#include <future>
#include <shellapi.h>

namespace harbour {
using namespace ui_detail;

namespace {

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

} // namespace

StartupLaunchConfig HarbourApp::LaunchConfig(std::span<const std::string> args) {
    std::error_code ec;
    const std::filesystem::path dir(CurrentExecutableDir());
    auto canonical = std::filesystem::canonical(dir, ec);
    if (ec) {
        canonical = dir;
    }
    return ResolveStartupConfig(args, canonical,
                                std::filesystem::is_regular_file(dir / "portable.flag", ec),
                                GetEnvPath(L"LOCALAPPDATA"), GetEnvPath(L"USERPROFILE"));
}

HarbourApp::~HarbourApp() noexcept { Shutdown(); }

bool HarbourApp::Initialize(const StartupLaunchConfig& launch) {
    portable_ = launch.portable;
    state_dir_ = launch.state_dir;
    InstallCrashHandler(state_dir_, CoreVersion());
    PruneCrashDirectory(state_dir_ / "crashes", 5U);
    bool secret_decrypt_failed = false;
    SessionSettings initial_settings;
    if (auto file = NativeFile::OpenReadOnly(launch.state_dir / "settings.dat")) {
        if (auto size = file->Size(); size && *size > 0 && *size <= 16U * 1024U * 1024U) {
            std::vector<std::byte> data(*size);
            if (auto read = file->ReadAt(0, data); read && *read == data.size()) {
                if (auto saved = DecodeSettings(data, &secret_decrypt_failed)) {
                    initial_settings = std::move(*saved);
                }
            }
        }
    }
    const bool moved_default =
        portable_ &&
        initial_settings.download_dir == initial_settings.state_dir.parent_path() / "downloads";
    initial_settings.state_dir = launch.state_dir;
    if (initial_settings.download_dir.empty() || initial_settings.download_dir == "downloads" ||
        moved_default) {
        initial_settings.download_dir = launch.download_dir;
    }

    session_ = std::make_unique<Session>(initial_settings);
    if (auto res = session_->Start(); !res) {
        return false;
    }
    if (secret_decrypt_failed) {
        session_->AppendLog(LogLevel::Warning, LogCategory::Session,
                            "Cleared saved proxy password because it could not be decrypted by the "
                            "current Windows user");
    }
    if (auto crash = ConsumeNewCrashNotice(state_dir_); crash.has_value()) {
        session_->AppendLog(LogLevel::Warning, LogCategory::Session,
                            std::format("Previous session crashed. Diagnostic files saved to {}",
                                        crash->dump_path.parent_path().string()));
    }

    SessionSettings active_settings = session_->CurrentSettings();
    std::error_code dir_ec;
    if (active_settings.download_dir == (launch.download_dir / "Harbour") &&
        !std::filesystem::exists(active_settings.download_dir, dir_ec)) {
        active_settings.download_dir = launch.download_dir;
        session_->UpdateSettings(active_settings);
    }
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
        column_order_ = restored_ui.column_order;
        search_history_ = restored_ui.search_history;
    }

    Win32Callbacks callbacks;
    callbacks.on_resize = [this](int width, int height, bool minimized) {
        if (!minimized && width > 0 && height > 0) {
            backend_.Resize(width, height);
            RebuildLayout();
            window_.RequestRedraw();
        }
    };
    callbacks.on_exit_size_move = [this]() {
        if (backend_.IsReady()) {
            SaveUiStateNow();
        }
    };
    callbacks.on_dpi_changed = [this](float) {
        RebuildLayout();
        window_.RequestRedraw();
    };
    callbacks.on_paint = [this]() { RenderFrame(); };
    callbacks.on_wake = [this]() { OnWakeFromSession(); };
    callbacks.on_cursor_tick = [this]() { OnCursorTick(); };
    callbacks.on_animation_tick = [this]() { window_.RequestRedraw(); };
    callbacks.on_system_settings_changed = [this]() {
        animations_enabled_ = Win32Window::SystemAnimationsEnabled();
        ApplyThemeMode(theme_mode_);
        RenderFrame();
    };
    callbacks.on_mouse_move = [this](float x, float y) { OnMouseMove(x, y); };
    callbacks.on_mouse_leave = [this]() {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        hovered_tooltip_.reset();
        window_.CancelHoverTimer();
        tooltip_fade_.Snap(0.0F);
        window_.SetCursorShape(CursorShape::Arrow);
        window_.RequestRedraw();
    };
    callbacks.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool ctrl,
                                       bool shift) { OnMouseButton(btn, down, x, y, ctrl, shift); };
    callbacks.on_mouse_double_click = [this](MouseButton btn, float x, float y) {
        return OnMouseDoubleClick(btn, x, y);
    };
    callbacks.on_capture_lost = [this]() {
        resizing_col_.reset();
        dragging_col_.reset();
        col_drag_active_ = false;
        search_input_.mouse_selecting = false;
        content_filter_input_.mouse_selecting = false;
        log_filter_input_.mouse_selecting = false;
        split_.EndDrag();
        table_scroll_.EndScrollbarDrag();
        sidebar_scroll_.EndScrollbarDrag();
        inspector_scroll_.EndScrollbarDrag();
        window_.SetCursorShape(CursorShape::Arrow);
        window_.RequestRedraw();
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
    callbacks.on_drop_text = [this](std::string text) {
        window_.ShowAndRestore();
        OpenMagnetWindow(text);
        window_.RequestRedraw();
    };
    callbacks.on_drag_state = [this](bool active, std::string hint) {
        drag_overlay_active_ = active;
        drag_overlay_hint_ = std::move(hint);
        window_.RequestRedraw();
    };
    callbacks.on_ipc_args = [this](std::vector<std::string> args) { HandleIncomingArgs(args); };
    callbacks.on_clipboard_update = [this]() {
        if (add_dialog_.IsOpen()) {
            return;
        }
        auto uri = ExtractClipboardMagnetUri(Win32Window::GetClipboardText(window_.Hwnd()));
        if (uri.empty() || uri == last_clipboard_magnet_) {
            return;
        }
        const auto magnet = ParseMagnetUri(uri);
        const auto hash = ToHex(magnet->info_hash);
        const auto v2 = magnet->info_hash_v2 ? ToHex(*magnet->info_hash_v2) : std::string{};
        if (snapshot_ && std::ranges::any_of(snapshot_->torrents, [&](const auto& t) {
                return t.info_hash_hex == hash || (!v2.empty() && t.info_hash_v2_hex == v2);
            })) {
            return;
        }
        last_clipboard_magnet_ = uri;
        window_.ShowAndRestore();
        OpenMagnetWindow(std::move(uri));
    };
    callbacks.on_tray_activate = [this]() { window_.RequestRedraw(); };
    callbacks.on_tray_command = [this](std::uint32_t cmd) { OnTrayCommand(cmd); };
    callbacks.on_close_requested = [this]() {
        SaveUiStateNow();
        return close_to_tray_ && !allow_background_quit_;
    };

    const bool hidden = launch.minimized && close_to_tray_ && launch.args.empty();
    const int init_w = restored_ui.has_window_rect ? 1280 : restored_ui.window_w;
    const int init_h = restored_ui.has_window_rect ? 760 : restored_ui.window_h;
    if (!window_.Create(L"Harbour", init_w, init_h, std::move(callbacks),
                        {.start_hidden = hidden,
                         .dark_title_bar = dark_theme_,
                         .min_width = 760,
                         .min_height = 480,
                         .instance_key = launch.instance_key})) {
        return false;
    }
    if (!window_.SetClipboardWatcherEnabled(active_settings.clipboard_magnet_watcher)) {
        window_.ShowTrayBalloon(L"Harbour", L"Could not enable clipboard monitoring.");
    }
    if (restored_ui.has_window_rect) {
        window_.RestorePlacementState(
            WindowPlacementState{restored_ui.window_x, restored_ui.window_y, restored_ui.window_w,
                                 restored_ui.window_h, restored_ui.window_maximized && !hidden});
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

    HandleIncomingArgs(launch.args);
    if (active_settings.check_for_updates_on_startup) {
        StartStartupUpdateCheck();
    }
    window_.PostWake();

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
    UninstallCrashHandler();
    if (sleep_inhibited_) {
        SetSystemSleepInhibited(false);
        sleep_inhibited_ = false;
    }
    if (startup_update_worker_.joinable()) {
        startup_update_worker_.request_stop();
        startup_update_worker_.join();
    }
    SaveUiStateNow();
    CloseSecondaryHost(add_host_);
    CloseSecondaryHost(create_host_);
    CloseSecondaryHost(label_host_);
    CloseSecondaryHost(options_host_);
    CloseSecondaryHost(settings_host_);
    CloseSecondaryHost(remove_host_);
    CloseSecondaryHost(about_host_);
    CloseSecondaryHost(update_host_);
    CloseSecondaryHost(stats_host_);
    CloseSecondaryHost(rss_host_);
    CloseSecondaryHost(search_host_);
    backend_.Shutdown();
    window_.Destroy();
    if (session_) {
        session_->SetSnapshotCallback({});
        auto fut = std::async(std::launch::async, [sess = std::move(session_)]() mutable {
            sess->Stop();
            sess.reset();
        });
        if (fut.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
            ExitProcess(0);
        }
    }
}

void HarbourApp::InitFonts() {
    sk_sp<SkFontMgr> fm = backend_.FontMgr();
    sk_sp<SkTypeface> regular;
    sk_sp<SkTypeface> semibold;
    sk_sp<SkTypeface> bold;
    if (fm) {
        regular = fm->matchFamilyStyle("Segoe UI", SkFontStyle::Normal());
        semibold = fm->matchFamilyStyle("Segoe UI", SkFontStyle(SkFontStyle::kSemiBold_Weight,
                                                                SkFontStyle::kNormal_Width,
                                                                SkFontStyle::kUpright_Slant));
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
        const float content_avail_h = std::max(0.0F, logical_h - 24.0F - 44.0F - 24.0F - 26.0F);
        split_.bottom_height = ClampSplitBottomHeight(split_.bottom_height, content_avail_h, 120.0F,
                                                      split_.min_bottom_height);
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
    sidebar_rect_ =
        sidebar_ptr != nullptr ? ToSkRect(sidebar_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    table_rect_ = ToSkRect(table_ptr->AbsoluteRect());
    split_rect_ = split_ptr != nullptr ? ToSkRect(split_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    inspector_rect_ =
        inspector_ptr != nullptr ? ToSkRect(inspector_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    inspector_tab_strip_rect_ =
        tab_strip_ptr != nullptr ? ToSkRect(tab_strip_ptr->AbsoluteRect()) : SkRect::MakeEmpty();
    statusbar_rect_ = ToSkRect(statusbar_ptr->AbsoluteRect());
}

void HarbourApp::OnWakeFromSession() {
    if (!session_) {
        return;
    }
    snapshot_ = session_->GetSnapshot();
    if (add_dialog_.IsOpen() && !add_dialog_.HasResolvedMetadata() && snapshot_ &&
        snapshot_->preview_meta &&
        snapshot_->preview_info_hash_hex == add_dialog_.MagnetInfoHashHex()) {
        add_dialog_.ApplyMetadataPreview(*snapshot_->preview_meta);
        add_host_.window.RequestRedraw();
    }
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
        if (snapshot_->log_generation != last_crash_log_gen_ && snapshot_->log_entries) {
            last_crash_log_gen_ = snapshot_->log_generation;
            UpdateCrashLogSnapshot(FormatRedactedCrashLogTail(*snapshot_->log_entries));
        }
        window_.SetTrayAltSpeedChecked(snapshot_->alt_speed_active);
        const bool has_dl = HasActiveDownloads();
        const bool want_sleep_inhibit =
            has_dl && session_->CurrentSettings().prevent_sleep_while_downloading;
        if (want_sleep_inhibit != sleep_inhibited_) {
            SetSystemSleepInhibited(want_sleep_inhibit);
            sleep_inhibited_ = want_sleep_inhibit;
        }
        const bool was_countdown = post_dl_sm_.IsCountdownActive();
        const auto fire = post_dl_sm_.OnTick(has_dl, std::chrono::steady_clock::now());
        if (!was_countdown && post_dl_sm_.IsCountdownActive() && window_.IsMinimized()) {
            window_.ShowTrayBalloon(
                L"Downloads Complete",
                ToWide(std::string(PostDownloadActionLabel(post_dl_sm_.Action())) +
                       " in 30 seconds"));
        }
        if (fire != PostDownloadAction::None) {
            ExecutePostDownloadAction(fire);
        }
        std::vector<TaskbarTorrentProgressInput> tb_inputs;
        tb_inputs.reserve(snapshot_->torrents.size());
        for (const auto& t : snapshot_->torrents) {
            prev_states_[t.id] = t.state;
            tb_inputs.push_back(TaskbarTorrentProgressInput{
                .is_downloading = (t.state == TorrentState::Downloading ||
                                   t.state == TorrentState::FetchingMetadata ||
                                   t.state == TorrentState::Checking),
                .is_paused = t.state == TorrentState::Paused,
                .is_error = (t.state == TorrentState::Error),
                .is_complete = (t.state == TorrentState::Seeding || t.progress >= 1.0),
                .verified_bytes = t.verified_bytes,
                .wanted_bytes = t.wanted_bytes,
            });
        }
        auto tb_sum = ComputeTaskbarProgress(tb_inputs);
        if (tb_sum.total != 0) {
            const double fraction =
                static_cast<double>(tb_sum.completed) / static_cast<double>(tb_sum.total);
            tb_sum.completed = static_cast<std::uint64_t>(fraction * 100.0 + 0.5);
            tb_sum.total = 100;
        }
        if (tb_sum != last_taskbar_summary_) {
            last_taskbar_summary_ = tb_sum;
            window_.SetTaskbarProgress(tb_sum.mode, tb_sum.completed, tb_sum.total);
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - last_chart_sample_ >= std::chrono::milliseconds(900)) {
            global_chart_.PushSample(
                static_cast<std::uint64_t>(std::max(0.0, snapshot_->total_download_bps)),
                static_cast<std::uint64_t>(std::max(0.0, snapshot_->total_upload_bps)));
            std::unordered_set<TorrentId> live_ids;
            live_ids.reserve(snapshot_->torrents.size());
            for (const auto& t : snapshot_->torrents) {
                live_ids.insert(t.id);
                torrent_charts_[t.id].PushSample(
                    static_cast<std::uint64_t>(std::max(0.0, t.download_bps)),
                    static_cast<std::uint64_t>(std::max(0.0, t.upload_bps)));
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
    if (rss_host_.active) {
        rss_host_.window.RequestRedraw();
    }
    if (search_host_.active) {
        search_host_.window.RequestRedraw();
    }
    if (stats_host_.active) {
        stats_host_.window.RequestRedraw();
    }
}

void HarbourApp::AddTooltipZone(SkRect rect, std::string text) {
    if (!rect.isEmpty() && !text.empty()) {
        tooltip_zones_.push_back(TooltipZone{
            UiRect{rect.left(), rect.top(), rect.width(), rect.height()}, std::move(text)});
    }
}

void HarbourApp::HandleIncomingArgs(const std::vector<std::string>& args) {
    for (const auto& arg : args) {
        if (arg.starts_with("magnet:")) {
            OpenMagnetWindow(arg);
            break;
        }
        const std::filesystem::path p(arg);
        if (std::filesystem::exists(p) && HasTorrentExtension(p)) {
            OpenTorrentFromPath(p);
            break;
        }
    }
    window_.RequestRedraw();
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
    active |= first_last_anim_.Step(dt, animations_enabled_);
    active |= super_seed_anim_.Step(dt, animations_enabled_);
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
    if (post_dl_sm_.IsCountdownActive()) {
        const auto fire =
            post_dl_sm_.OnTick(HasActiveDownloads(), std::chrono::steady_clock::now());
        if (fire != PostDownloadAction::None) {
            ExecutePostDownloadAction(fire);
        }
        window_.RequestRedraw();
    }
    if (search_input_.focused || content_filter_input_.focused || log_filter_input_.focused) {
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
    if (rss_host_.active) {
        rss_host_.window.RequestRedraw();
    }
    if (label_host_.active) {
        label_host_.window.RequestRedraw();
    }
    if (options_host_.active) {
        options_host_.window.RequestRedraw();
    }
    if (stats_host_.active) {
        stats_host_.window.RequestRedraw();
    }
    if (search_host_.active) {
        search_host_.window.RequestRedraw();
    }
    if (stats_host_.active) {
        stats_host_.window.RequestRedraw();
    }
}

void HarbourApp::ResetCursorBlink() noexcept {
    cursor_visible_ = true;
    window_.ResetCursorTimer(700);
}

bool HarbourApp::HasActiveDownloads() const noexcept {
    if (!snapshot_) {
        return false;
    }
    for (const auto& t : snapshot_->torrents) {
        if (t.state == TorrentState::Downloading || t.state == TorrentState::FetchingMetadata ||
            t.state == TorrentState::Checking) {
            return true;
        }
    }
    return false;
}

void HarbourApp::ExecutePostDownloadAction(PostDownloadAction action) {
    if (action == PostDownloadAction::ExitHarbour) {
        allow_background_quit_ = true;
        window_.RequestQuit();
    } else if (action == PostDownloadAction::Sleep) {
        (void)ExecuteSystemPowerAction(SystemPowerAction::Sleep);
    } else if (action == PostDownloadAction::Hibernate) {
        (void)ExecuteSystemPowerAction(SystemPowerAction::Hibernate);
    } else if (action == PostDownloadAction::Shutdown) {
        allow_background_quit_ = true;
        (void)ExecuteSystemPowerAction(SystemPowerAction::Shutdown);
        window_.RequestQuit();
    }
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
    if (stats_host_.active) {
        stats_host_.window.SetDarkTitleBar(dark_theme_);
        stats_host_.window.RequestRedraw();
    }
    if (about_host_.active) {
        about_host_.window.SetDarkTitleBar(dark_theme_);
        about_host_.window.RequestRedraw();
    }
    if (update_host_.active) {
        update_host_.window.SetDarkTitleBar(dark_theme_);
        update_host_.window.RequestRedraw();
    }
    if (rss_host_.active) {
        rss_host_.window.SetDarkTitleBar(dark_theme_);
        rss_host_.window.RequestRedraw();
    }
    if (search_host_.active) {
        search_host_.window.SetDarkTitleBar(dark_theme_);
        search_host_.window.RequestRedraw();
    }
}

void HarbourApp::ScrollTableRowIntoView(std::size_t row_idx) noexcept {
    const float body_h = std::max(0.0F, table_rect_.height() - TableTopOffset() - kTableHeaderH);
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
    state.column_order = column_order_;
    state.search_history = search_history_;
    (void)SaveUiStateAtomic(ui_state_path_, state);
}

void HarbourApp::RevealTorrentInExplorer(const TorrentSnapshot& t) noexcept {
    if (t.save_path.empty()) {
        return;
    }
    std::error_code ec;
    const std::filesystem::path save(t.save_path);
    if (t.files.size() == 1U && !t.files[0].relative_path.empty()) {
        const std::filesystem::path target = save / t.files[0].relative_path;
        if (std::filesystem::exists(target, ec)) {
            const std::wstring args = L"/select,\"" + target.wstring() + L"\"";
            ShellExecuteW(window_.Hwnd(), L"open", L"explorer.exe", args.c_str(), nullptr,
                          SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteW(window_.Hwnd(), L"open", save.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void HarbourApp::OpenContentFile(const TorrentSnapshot& t, std::size_t file_index,
                                 bool reveal_folder) noexcept {
    if (t.save_path.empty() || file_index >= t.files.size()) {
        return;
    }
    const auto& f = t.files[file_index];
    const std::filesystem::path target = std::filesystem::path(t.save_path) / f.relative_path;
    std::error_code ec;
    if (reveal_folder) {
        if (std::filesystem::exists(target, ec)) {
            const std::wstring args = L"/select,\"" + target.wstring() + L"\"";
            ShellExecuteW(window_.Hwnd(), L"open", L"explorer.exe", args.c_str(), nullptr,
                          SW_SHOWNORMAL);
        } else {
            const std::filesystem::path dir = target.has_parent_path()
                                                  ? target.parent_path()
                                                  : std::filesystem::path(t.save_path);
            ShellExecuteW(window_.Hwnd(), L"open", dir.wstring().c_str(), nullptr, nullptr,
                          SW_SHOWNORMAL);
        }
        return;
    }
    if (f.completed_bytes < f.length || !std::filesystem::is_regular_file(target, ec)) {
        return;
    }
    ShellExecuteW(window_.Hwnd(), L"open", target.wstring().c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

void HarbourApp::AutoFitColumnWidth(std::size_t logical_col, const SessionSnapshot& snap) {
    if (logical_col >= kTableColumnCount || col_widths_[logical_col] <= 0.0F) {
        return;
    }
    const auto hdr = kTableHeaders[logical_col];
    float max_w = font_header_.measureText(hdr.data(), hdr.size(), SkTextEncoding::kUTF8) + 28.0F;
    const auto rows = FilteredAndSortedRows(snap);
    const std::size_t sample_count = std::min<std::size_t>(rows.size(), 150U);
    auto measure = [&](std::string_view text) {
        return font_body_.measureText(text.data(), text.size(), SkTextEncoding::kUTF8) + 16.0F;
    };
    for (std::size_t i = 0U; i < sample_count; ++i) {
        const TorrentSnapshot* t = rows[i];
        std::string buf;
        switch (logical_col) {
        case 0:
            buf = t->queue_position > 0U ? std::to_string(t->queue_position) : "*";
            break;
        case 1:
            buf = t->name;
            break;
        case 2:
            buf = FormatBytes(t->wanted_bytes > 0 ? t->wanted_bytes : t->total_bytes);
            break;
        case 3:
            buf = "100.0%";
            break;
        case 4:
            buf = std::string(TorrentStateText(t->state));
            break;
        case 5:
            buf = t->has_swarm_counts ? std::format("{} ({})", t->connected_seeds, t->total_seeders)
                                      : std::to_string(t->connected_seeds);
            break;
        case 6:
            buf = t->has_swarm_counts
                      ? std::format("{} ({})", t->connected_peers, t->total_leechers)
                      : std::to_string(t->connected_peers);
            break;
        case 7:
            buf = FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->download_bps)));
            break;
        case 8:
            buf = FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->upload_bps)));
            break;
        case 9:
            buf = FormatEta(t->eta_seconds > 0 ? static_cast<std::uint64_t>(t->eta_seconds) : 0ULL);
            break;
        case 10: {
            const double ratio = t->verified_bytes > 0 ? static_cast<double>(t->uploaded_bytes) /
                                                             static_cast<double>(t->verified_bytes)
                                                       : 0.0;
            buf = std::format("{:.2f}", ratio);
            break;
        }
        case 11:
            buf = t->category;
            break;
        case 12:
        case 13: {
            const std::int64_t sec =
                logical_col == 12 ? t->added_unix_time : t->completed_unix_time;
            if (sec > 0) {
                const auto tt = static_cast<std::time_t>(sec);
                std::tm local{};
                char txt[24]{};
                if (localtime_s(&local, &tt) == 0 &&
                    std::strftime(txt, sizeof(txt), "%Y-%m-%d %H:%M", &local) > 0) {
                    buf = txt;
                }
            } else {
                buf = "-";
            }
            break;
        }
        case 14:
            buf = t->piece_count > 0 ? std::format("{:.3f}", t->availability) : "-";
            break;
        case 15:
            for (const auto& tag : t->tags) {
                if (!buf.empty()) {
                    buf += ", ";
                }
                buf += tag;
            }
            break;
        case 16:
            buf = t->save_path;
            break;
        }
        max_w = std::max(max_w, measure(buf));
    }
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        if (custom_col_widths_[i] <= 0.0F && col_widths_[i] > 0.0F) {
            custom_col_widths_[i] = col_widths_[i];
        }
    }
    custom_col_widths_[logical_col] = std::clamp(max_w, kMinTableColumnWidths[logical_col], 520.0F);
    SaveUiStateNow();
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

std::vector<const TorrentSnapshot*>
HarbourApp::FilteredAndSortedRows(const SessionSnapshot& snap) const {
    std::vector<const TorrentSnapshot*> out;
    out.reserve(snap.torrents.size());

    for (const auto& t : snap.torrents) {
        bool keep = true;
        switch (active_filter_) {
        case SidebarFilter::All:
            break;
        case SidebarFilter::Downloading:
            keep =
                (t.state == TorrentState::Downloading || t.state == TorrentState::FetchingMetadata);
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
            keep = std::ranges::any_of(
                t.trackers, [](const auto& tr) { return IsTrackerErrorStatus(tr.status); });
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
            std::vector<std::string> tracker_urls;
            tracker_urls.reserve(t.trackers.size());
            for (const auto& tr : t.trackers) {
                tracker_urls.push_back(tr.url);
            }
            const TorrentSearchInput search_in{
                .name = t.name,
                .category = t.category,
                .tags = t.tags,
                .tracker_urls = tracker_urls,
                .save_path = t.save_path,
                .info_hash_hex = t.info_hash_hex,
                .info_hash_v2_hex = t.info_hash_v2_hex,
            };
            if (!MatchesTorrentSearchFilter(search_in, search_input_.text, filter_by_)) {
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
            cmp = (a->wanted_bytes < b->wanted_bytes) ? -1
                                                      : (a->wanted_bytes > b->wanted_bytes ? 1 : 0);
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
            if (cmp == 0) {
                cmp = (a->total_seeders < b->total_seeders)
                          ? -1
                          : (a->total_seeders > b->total_seeders ? 1 : 0);
            }
            break;
        case 6:
            cmp = (a->connected_peers < b->connected_peers)
                      ? -1
                      : (a->connected_peers > b->connected_peers ? 1 : 0);
            if (cmp == 0) {
                cmp = (a->total_leechers < b->total_leechers)
                          ? -1
                          : (a->total_leechers > b->total_leechers ? 1 : 0);
            }
            break;
        case 7:
            cmp = (a->download_bps < b->download_bps) ? -1
                                                      : (a->download_bps > b->download_bps ? 1 : 0);
            break;
        case 8:
            cmp = (a->upload_bps < b->upload_bps) ? -1 : (a->upload_bps > b->upload_bps ? 1 : 0);
            break;
        case 9:
            cmp =
                (a->eta_seconds < b->eta_seconds) ? -1 : (a->eta_seconds > b->eta_seconds ? 1 : 0);
            break;
        case 10: {
            const double ra = ShareRatioSortValue(a->uploaded_bytes, a->verified_bytes);
            const double rb = ShareRatioSortValue(b->uploaded_bytes, b->verified_bytes);
            cmp = (ra < rb) ? -1 : (ra > rb ? 1 : 0);
            break;
        }
        case 12:
            cmp = (a->added_unix_time > b->added_unix_time) -
                  (a->added_unix_time < b->added_unix_time);
            break;
        case 13:
            cmp = (a->completed_unix_time > b->completed_unix_time) -
                  (a->completed_unix_time < b->completed_unix_time);
            break;
        case 14:
            cmp = (a->availability > b->availability) - (a->availability < b->availability);
            break;
        case 15:
            cmp = (a->tags > b->tags) - (a->tags < b->tags);
            break;
        case 16:
            cmp = a->save_path.compare(b->save_path);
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

std::vector<const LogEntry*> HarbourApp::FilteredLogEntries() const {
    std::vector<const LogEntry*> out;
    if (!snapshot_ || !snapshot_->log_entries) {
        return out;
    }
    const std::string_view q = log_filter_input_.text;
    out.reserve(snapshot_->log_entries->size());
    for (const auto& e : *snapshot_->log_entries) {
        if (e.level == LogLevel::Info && !log_show_info_) {
            continue;
        }
        if (e.level == LogLevel::Warning && !log_show_warn_) {
            continue;
        }
        if (e.level == LogLevel::Error && !log_show_error_) {
            continue;
        }
        if (!q.empty() && !ContainsCaseInsensitive(e.message, q)) {
            continue;
        }
        out.push_back(&e);
    }
    return out;
}

} // namespace harbour
