#include "ui/app.hpp"
#include "ui/app_helpers.hpp"

#include "core/version.hpp"
#include "platform/file.hpp"
#include "platform/network_interface.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/http_client.hpp"
#include "ui/layout/search_helpers.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <chrono>
#include <shellapi.h>

namespace harbour {
using namespace ui_detail;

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
    add_dialog_.OpenTorrent(path, std::move(*meta), cur_cfg.download_dir, cur_cfg.categories,
                            cur_cfg.default_auto_tmm, last_save_dir_);
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(add_host_, add_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            add_dialog_.OnMouseUp();
            add_host_.window.RequestRedraw();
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
            OpenNextQueuedTorrentDrop();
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
        auto get_clip = [this]() { return Win32Window::GetClipboardText(add_host_.window.Hwnd()); };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(add_host_.window.Hwnd(), text);
        };
        if (add_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!add_dialog_.IsOpen()) {
                CloseSecondaryHost(add_host_);
                OpenNextQueuedTorrentDrop();
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                add_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_close_requested = [this]() {
        add_dialog_.Close();
        CloseSecondaryHost(add_host_);
        OpenNextQueuedTorrentDrop();
        window_.RequestRedraw();
        return false;
    };

    if (EnsureSecondaryHost(add_host_, L"Add Torrent", 760, 484, std::move(cb), true, 620, 440)) {
        RenderDialogHost(add_host_, add_dialog_);
    }
}

void HarbourApp::OpenNextQueuedTorrentDrop() {
    while (!pending_torrent_drops_.empty() && !add_dialog_.IsOpen()) {
        std::filesystem::path next = std::move(pending_torrent_drops_.front());
        pending_torrent_drops_.pop_front();
        OpenTorrentFromPath(next);
    }
}

void HarbourApp::OpenMagnetWindow(std::string initial_text) {
    if (!session_) {
        return;
    }
    CloseSecondaryHost(add_host_);
    const auto cur_cfg = session_->CurrentSettings();
    add_dialog_.OpenMagnet(cur_cfg.download_dir, std::move(initial_text), cur_cfg.categories,
                           cur_cfg.default_auto_tmm, last_save_dir_);
    ResetCursorBlink();
    last_magnet_preview_uri_ = std::string(add_dialog_.MagnetUriText());
    if (!last_magnet_preview_uri_.empty()) {
        session_->StartMagnetMetadataPreview(last_magnet_preview_uri_);
    }

    auto sync_preview = [this]() {
        if (!add_dialog_.IsOpen()) {
            last_magnet_preview_uri_.clear();
            session_->CancelMagnetMetadataPreview();
            return;
        }
        const std::string cur(add_dialog_.MagnetUriText());
        if (cur != last_magnet_preview_uri_) {
            last_magnet_preview_uri_ = cur;
            session_->StartMagnetMetadataPreview(cur);
        }
    };

    Win32Callbacks cb = MakeBaseDialogCallbacks(add_host_, add_dialog_);
    cb.on_mouse_button = [this, sync_preview](MouseButton btn, bool down, float px, float py, bool,
                                              bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            add_dialog_.OnMouseUp();
            add_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, add_host_.window.DpiScale());
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(add_host_.window.Hwnd());
        };
        add_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        ApplyPendingDialogSubmissions();
        sync_preview();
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
    cb.on_key = [this, sync_preview](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() { return Win32Window::GetClipboardText(add_host_.window.Hwnd()); };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(add_host_.window.Hwnd(), text);
        };
        if (add_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            sync_preview();
            if (!add_dialog_.IsOpen()) {
                CloseSecondaryHost(add_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                add_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_char = [this, sync_preview](std::uint32_t cp) {
        if (add_dialog_.OnChar(cp)) {
            sync_preview();
            ResetCursorBlink();
            add_host_.window.RequestRedraw();
        }
    };
    cb.on_close_requested = [this]() {
        add_dialog_.Close();
        last_magnet_preview_uri_.clear();
        if (session_) {
            session_->CancelMagnetMetadataPreview();
        }
        CloseSecondaryHost(add_host_);
        return true;
    };

    if (EnsureSecondaryHost(add_host_, L"Add Magnet", 760, 484, std::move(cb), true, 620, 440)) {
        RenderDialogHost(add_host_, add_dialog_);
    }
}

void HarbourApp::OpenSettingsWindow(int initial_tab) {
    if (!session_) {
        return;
    }
    if (settings_host_.active && settings_host_.window.Hwnd() != nullptr) {
        if (initial_tab >= 0) {
            settings_dialog_.SelectTab(initial_tab);
        }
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
    settings_dialog_.Open(cur, AreShellAssociationsRegistered(), filter_rules,
                          IsAutoStartEnabled(portable_));
    if (initial_tab >= 0) {
        settings_dialog_.SelectTab(initial_tab);
    }
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(settings_host_, settings_dialog_);
    cb.on_mouse_move = [this](float px, float py) {
        const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (settings_dialog_.OnMouseMove(lx, ly)) {
            settings_host_.window.SetCursorShape(settings_dialog_.CursorForPoint(lx, ly));
            if (settings_dialog_.ConsumeTooltipChanged()) {
                if (settings_dialog_.HasPendingTooltip()) {
                    settings_host_.window.ScheduleHoverTimer(410);
                } else {
                    settings_host_.window.CancelHoverTimer();
                }
            }
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            settings_dialog_.OnMouseUp();
            settings_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, settings_host_.window.DpiScale());
        const ThemeMode was_mode = settings_dialog_.DraftThemeMode();
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(settings_host_.window.Hwnd());
        };
        auto pick_filter_file = [this]() {
            return Win32Window::BrowseFileDialog(
                settings_host_.window.Hwnd(), L"Select IP Blocklist File",
                L"IP Blocklists (*.p2p;*.dat;*.txt)", L"*.p2p;*.dat;*.txt");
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
        settings_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder, pick_filter_file,
                                     set_associations, clear_banned);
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
            settings_host_.window.CancelHoverTimer();
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (settings_dialog_.OnMouseWheel(delta_y)) {
            settings_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(settings_host_.window.Hwnd());
        };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(settings_host_.window.Hwnd(), text);
        };
        if (settings_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            const bool saved = ApplyPendingDialogSubmissions();
            if (!settings_dialog_.IsOpen()) {
                if (!saved) {
                    ApplyThemeMode(pre_settings_theme_mode_);
                }
                CloseSecondaryHost(settings_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                settings_host_.window.CancelHoverTimer();
                settings_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_close_requested = [this]() {
        settings_dialog_.Close();
        ApplyThemeMode(pre_settings_theme_mode_);
        CloseSecondaryHost(settings_host_);
        return true;
    };

    if (EnsureSecondaryHost(settings_host_, L"Settings", 660, 548, std::move(cb), false)) {
        RenderDialogHost(settings_host_, settings_dialog_);
    }
}

void HarbourApp::OpenCreateTorrentWindow(const std::filesystem::path& prefill_source) {
    if (!session_) {
        return;
    }
    if (create_host_.active && create_host_.window.Hwnd() != nullptr) {
        if (!prefill_source.empty() && !create_dialog_.IsBuilding()) {
            create_dialog_.Open(prefill_source);
        }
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
    create_dialog_.Open(prefill_source);
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(create_host_, create_dialog_);
    cb.on_wake = [this]() {
        ApplyPendingDialogSubmissions();
        if (!create_dialog_.IsOpen() && create_host_.active) {
            CloseSecondaryHost(create_host_);
            window_.RequestRedraw();
        } else if (create_host_.active) {
            RenderDialogHost(create_host_, create_dialog_);
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            create_dialog_.OnMouseUp();
            create_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, create_host_.window.DpiScale());
        auto pick_file = [this]() {
            return Win32Window::BrowseFileDialog(create_host_.window.Hwnd(), L"Select Source File",
                                                 L"All Files (*.*)", L"*.*");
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
            RenderDialogHost(create_host_, create_dialog_);
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(create_host_.window.Hwnd());
        };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(create_host_.window.Hwnd(), text);
        };
        if (create_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!create_dialog_.IsOpen()) {
                CloseSecondaryHost(create_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderDialogHost(create_host_, create_dialog_);
            }
        }
    };

    if (EnsureSecondaryHost(create_host_, L"Create Torrent", 560, 476, std::move(cb), false)) {
        create_host_.window.RequestRedraw();
    }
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

    Win32Callbacks cb = MakeBaseDialogCallbacks(label_host_, label_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            label_dialog_.OnMouseUp();
            label_host_.window.RequestRedraw();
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
            RenderDialogHost(label_host_, label_dialog_);
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(label_host_.window.Hwnd());
        };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(label_host_.window.Hwnd(), text);
        };
        if (label_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!label_dialog_.IsOpen()) {
                CloseSecondaryHost(label_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderDialogHost(label_host_, label_dialog_);
            }
        }
    };

    const std::wstring title = is_category ? L"Add Category" : L"Add Tag";
    const int height = is_category ? 218 : 164;
    if (EnsureSecondaryHost(label_host_, title, 440, height, std::move(cb), false)) {
        RenderDialogHost(label_host_, label_dialog_);
    }
}

void HarbourApp::OpenRenameWindow(TorrentId torrent_id, std::string current_name,
                                  std::optional<std::size_t> file_index) {
    if (!session_) {
        return;
    }
    CloseSecondaryHost(label_host_);
    label_dialog_.OpenRename(std::move(current_name), torrent_id, file_index);
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(label_host_, label_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            label_dialog_.OnMouseUp();
            label_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, label_host_.window.DpiScale());
        label_dialog_.OnMouseDown(px / dpi, py / dpi, {});
        ApplyPendingDialogSubmissions();
        if (!label_dialog_.IsOpen()) {
            CloseSecondaryHost(label_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            RenderDialogHost(label_host_, label_dialog_);
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() {
            return Win32Window::GetClipboardText(label_host_.window.Hwnd());
        };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(label_host_.window.Hwnd(), text);
        };
        if (label_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!label_dialog_.IsOpen()) {
                CloseSecondaryHost(label_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderDialogHost(label_host_, label_dialog_);
            }
        }
    };

    const std::wstring title = file_index.has_value() ? L"Rename File" : L"Rename Torrent";
    if (EnsureSecondaryHost(label_host_, title, 440, 164, std::move(cb), false)) {
        RenderDialogHost(label_host_, label_dialog_);
    }
}

void HarbourApp::OpenOptionsWindow(TorrentOptionsDialog::Tab initial_tab) {
    if (!session_ || !snapshot_ || selected_ids_.empty()) {
        return;
    }
    std::vector<const TorrentSnapshot*> selected_snaps;
    for (const auto& t : snapshot_->torrents) {
        if (selected_ids_.contains(t.id)) {
            selected_snaps.push_back(&t);
        }
    }
    if (selected_snaps.empty()) {
        return;
    }
    CloseSecondaryHost(options_host_);
    if (selected_snaps.size() == 1U) {
        options_dialog_.Open(*selected_snaps[0], initial_tab);
    } else {
        options_dialog_.OpenBatch(selected_snaps);
    }
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(options_host_, options_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            options_dialog_.OnMouseUp();
            options_host_.window.RequestRedraw();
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
            RenderDialogHost(options_host_, options_dialog_);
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
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(options_host_.window.Hwnd(), text);
        };
        if (options_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!options_dialog_.IsOpen()) {
                CloseSecondaryHost(options_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                RenderDialogHost(options_host_, options_dialog_);
            }
        }
    };

    const std::wstring title =
        selected_snaps.size() > 1U
            ? (L"Batch Torrent Options (" + std::to_wstring(selected_snaps.size()) + L")")
            : L"Torrent Options";
    if (EnsureSecondaryHost(options_host_, title, 640, 480, std::move(cb), true, 520, 420)) {
        RenderDialogHost(options_host_, options_dialog_);
    }
}

bool HarbourApp::EnsureSecondaryHost(SecondaryHost& host, const std::wstring& title, int width,
                                     int height, Win32Callbacks callbacks, bool resizable,
                                     int min_width, int min_height) {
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
    opts.dark_title_bar = dark_theme_;
    opts.min_width = min_width;
    opts.min_height = min_height;
    if (!host.window.Create(title, width, height, std::move(callbacks), opts)) {
        return false;
    }
    host.window.SetDarkTitleBar(dark_theme_);
    if (!host.backend.Initialize(host.window.Hwnd(), host.window.ClientWidth(),
                                 host.window.ClientHeight())) {
        host.window.Destroy();
        return false;
    }
    host.active = true;
    host.last_anim_time = std::chrono::steady_clock::now();
    BringWindowToTop(host.window.Hwnd());
    SetForegroundWindow(host.window.Hwnd());
    return true;
}

void HarbourApp::CloseSecondaryHost(SecondaryHost& host) noexcept {
    if (!host.active && host.window.Hwnd() == nullptr) {
        return;
    }
    const bool had_focus =
        host.window.Hwnd() != nullptr && GetForegroundWindow() == host.window.Hwnd();
    host.active = false;
    host.backend.Shutdown();
    host.window.Destroy();
    if (!shutdown_done_ && had_focus && window_.Hwnd() != nullptr &&
        IsWindowVisible(window_.Hwnd()) && !window_.IsMinimized()) {
        BringWindowToTop(window_.Hwnd());
        SetForegroundWindow(window_.Hwnd());
    }
}

template <typename Dialog> void HarbourApp::RenderDialogHost(SecondaryHost& host, Dialog& dialog) {
    if (!host.active || host.window.IsMinimized() || !dialog.IsOpen()) {
        return;
    }
    SkCanvas* canvas = host.backend.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    const float dpi = std::max(1.0F, host.window.DpiScale());
    const float logical_w = static_cast<float>(host.backend.Width()) / dpi;
    const float logical_h = static_cast<float>(host.backend.Height()) / dpi;

    canvas->save();
    canvas->scale(dpi, dpi);
    const DialogFonts fonts{font_header_, font_body_, font_small_};
    if constexpr (requires {
                      dialog.Draw(canvas, logical_w, logical_h, fonts, palette_, cursor_visible_,
                                  snapshot_.get());
                  }) {
        dialog.Draw(canvas, logical_w, logical_h, fonts, palette_, cursor_visible_,
                    snapshot_.get());
    } else if constexpr (requires {
                             dialog.Draw(canvas, logical_w, logical_h, fonts, palette_,
                                         cursor_visible_);
                         }) {
        dialog.Draw(canvas, logical_w, logical_h, fonts, palette_, cursor_visible_);
    } else if constexpr (requires {
                             dialog.Draw(canvas, logical_w, logical_h, fonts, palette_,
                                         snapshot_.get());
                         }) {
        dialog.Draw(canvas, logical_w, logical_h, fonts, palette_, snapshot_.get());
    } else {
        dialog.Draw(canvas, logical_w, logical_h, fonts, palette_);
    }
    canvas->restore();
    host.backend.EndFrame();
    if constexpr (requires { dialog.IsAnimating(); }) {
        host.window.SetAnimationActive(dialog.IsAnimating());
    }
}

template <typename Dialog>
Win32Callbacks HarbourApp::MakeBaseDialogCallbacks(SecondaryHost& host, Dialog& dialog) {
    Win32Callbacks cb;
    cb.on_resize = [this, &host, &dialog](int w, int h, bool minimized) {
        if (!minimized && host.active) {
            host.backend.Resize(w, h);
            RenderDialogHost(host, dialog);
        }
    };
    cb.on_dpi_changed = [this, &host, &dialog](float) {
        if (host.active) {
            host.backend.Resize(host.window.ClientWidth(), host.window.ClientHeight());
            RenderDialogHost(host, dialog);
        }
    };
    cb.on_paint = [this, &host, &dialog]() { RenderDialogHost(host, dialog); };
    if constexpr (requires(float dt) { dialog.StepAnimation(dt, animations_enabled_); }) {
        cb.on_animation_tick = [this, &host, &dialog]() {
            const auto now = std::chrono::steady_clock::now();
            const float dt =
                host.last_anim_time.time_since_epoch().count() > 0
                    ? std::clamp(std::chrono::duration<float>(now - host.last_anim_time).count(),
                                 0.001F, 0.05F)
                    : 0.016F;
            host.last_anim_time = now;
            const bool active = dialog.StepAnimation(dt, animations_enabled_);
            host.window.SetAnimationActive(active);
            host.window.RequestRedraw();
        };
    }
    cb.on_mouse_move = [&host, &dialog](float px, float py) {
        const float dpi = std::max(1.0F, host.window.DpiScale());
        const float lx = px / dpi;
        const float ly = py / dpi;
        if (dialog.OnMouseMove(lx, ly)) {
            host.window.SetCursorShape(dialog.CursorForPoint(lx, ly));
            host.window.RequestRedraw();
        }
    };
    cb.on_mouse_leave = [&host, &dialog]() {
        (void)dialog.OnMouseMove(-1.0F, -1.0F);
        host.window.CancelHoverTimer();
        host.window.SetCursorShape(CursorShape::Arrow);
        host.window.RequestRedraw();
    };
    if constexpr (requires(std::uint32_t cp) { dialog.OnChar(cp); }) {
        cb.on_char = [this, &host, &dialog](std::uint32_t codepoint) {
            if (dialog.OnChar(codepoint)) {
                ResetCursorBlink();
                host.window.RequestRedraw();
            }
        };
    }
    cb.on_close_requested = [this, &host, &dialog]() {
        dialog.Close();
        CloseSecondaryHost(host);
        return true;
    };
    if constexpr (requires { dialog.OnMouseUp(); }) {
        cb.on_capture_lost = [&host, &dialog]() {
            dialog.OnMouseUp();
            host.window.RequestRedraw();
        };
    }
    cb.on_destroyed = [&host]() { host.active = false; };
    return cb;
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

    Win32Callbacks cb = MakeBaseDialogCallbacks(remove_host_, remove_dialog_);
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

    if (EnsureSecondaryHost(remove_host_, L"Remove Torrent", 440, 168, std::move(cb), false)) {
        SetForegroundWindow(remove_host_.window.Hwnd());
        RenderDialogHost(remove_host_, remove_dialog_);
    }
}

void HarbourApp::OpenAboutWindow() {
    CloseSecondaryHost(about_host_);
    about_dialog_.Open();

    Win32Callbacks cb = MakeBaseDialogCallbacks(about_host_, about_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            about_dialog_.OnMouseUp();
            about_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, about_host_.window.DpiScale());
        switch (about_dialog_.OnMouseDown(px / dpi, py / dpi)) {
        case AboutDialog::Action::Close:
            CloseSecondaryHost(about_host_);
            break;
        case AboutDialog::Action::CopyInfo:
            Win32Window::SetClipboardText(about_host_.window.Hwnd(),
                                          AboutDialog::BuildSystemInfoText());
            about_host_.window.RequestRedraw();
            break;
        case AboutDialog::Action::CheckUpdates:
            CloseSecondaryHost(about_host_);
            OpenUpdateWindow();
            break;
        case AboutDialog::Action::OpenSource:
            ShellExecuteW(about_host_.window.Hwnd(), L"open",
                          ToWide(AboutDialog::kSourceUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case AboutDialog::Action::None:
            about_host_.window.RequestRedraw();
            break;
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (about_dialog_.OnMouseWheel(delta_y)) {
            about_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (!down) {
            return;
        }
        if (about_dialog_.OnKeyDown(vk)) {
            CloseSecondaryHost(about_host_);
        } else {
            about_host_.window.RequestRedraw();
        }
    };

    if (EnsureSecondaryHost(about_host_, L"About Harbour", 460, 424, std::move(cb), false)) {
        RenderDialogHost(about_host_, about_dialog_);
    }
}

void HarbourApp::OpenUpdateWindow(std::optional<GitHubReleaseInfo> preloaded) {
    if (!session_) {
        return;
    }
    if (update_host_.active && update_host_.window.Hwnd() != nullptr) {
        update_host_.window.ShowAndRestore();
        SetForegroundWindow(update_host_.window.Hwnd());
        update_host_.window.RequestRedraw();
        return;
    }
    update_dialog_.SetWakeCallback([this]() {
        if (update_host_.active && update_host_.window.Hwnd() != nullptr) {
            update_host_.window.PostWake();
        }
    });
    update_dialog_.Open(session_->CurrentSettings(), std::move(preloaded));

    Win32Callbacks cb = MakeBaseDialogCallbacks(update_host_, update_dialog_);
    cb.on_wake = [this]() {
        if (update_host_.active) {
            update_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            update_dialog_.OnMouseUp();
            update_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, update_host_.window.DpiScale());
        auto open_url = [this](std::string_view url) {
            ShellExecuteW(update_host_.window.Hwnd(), L"open", ToWide(url).c_str(), nullptr,
                          nullptr, SW_SHOWNORMAL);
        };
        if (update_dialog_.OnMouseDown(px / dpi, py / dpi, open_url)) {
            CloseSecondaryHost(update_host_);
        } else {
            update_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (update_dialog_.OnMouseWheel(delta_y)) {
            update_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (down && update_dialog_.OnKeyDown(vk)) {
            CloseSecondaryHost(update_host_);
        }
    };

    if (EnsureSecondaryHost(update_host_, L"Check for Updates", 520, 380, std::move(cb), true, 460,
                            320)) {
        RenderDialogHost(update_host_, update_dialog_);
    }
}

void HarbourApp::StartStartupUpdateCheck() {
    if (!session_) {
        return;
    }
    if (startup_update_worker_.joinable()) {
        startup_update_worker_.request_stop();
        startup_update_worker_.join();
    }
    const SessionSettings cfg = session_->CurrentSettings();
    const ProxySettings proxy = cfg.proxy;
    const std::string bind_iface = cfg.bind_interface;
    startup_update_worker_ = std::jthread([this, proxy, bind_iface](std::stop_token st) {
        BindConfig bind_cfg{};
        const BindConfig* bind_ptr = nullptr;
        if (!bind_iface.empty()) {
            const auto resolved = ResolveBoundInterface(bind_iface, EnumerateNetworkInterfaces());
            bind_cfg = BindConfig{resolved.requested, resolved.ipv4, resolved.ipv6};
            bind_ptr = &bind_cfg;
        }
        const ProxySettings* proxy_ptr = proxy.enabled ? &proxy : nullptr;
        const std::vector<std::pair<std::string, std::string>> headers{
            {"Accept", "application/vnd.github+json"}};
        auto resp =
            HttpClient::Request("GET", kGitHubLatestReleaseApiUrl, headers, {},
                                std::chrono::milliseconds(8000), 3, proxy_ptr, nullptr, bind_ptr);
        if (st.stop_requested() || !resp || resp->status_code != 200) {
            return;
        }
        const std::string_view json(reinterpret_cast<const char*>(resp->body.data()),
                                    resp->body.size());
        auto parsed = ParseGitHubReleaseJson(json);
        if (!parsed || parsed->draft || parsed->prerelease ||
            !IsUpdateAvailable(CoreVersion(), parsed->tag_name)) {
            return;
        }
        {
            std::scoped_lock lock(startup_update_mutex_);
            available_update_ = std::move(*parsed);
        }
        window_.PostWake();
    });
}

void HarbourApp::OpenStatisticsWindow() {
    if (stats_host_.active && stats_host_.window.Hwnd() != nullptr) {
        stats_host_.window.ShowAndRestore();
        SetForegroundWindow(stats_host_.window.Hwnd());
        stats_host_.window.RequestRedraw();
        return;
    }
    stats_dialog_.Open();

    Win32Callbacks cb = MakeBaseDialogCallbacks(stats_host_, stats_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        if (!down || btn != MouseButton::Left) {
            return;
        }
        const float dpi = std::max(1.0F, stats_host_.window.DpiScale());
        if (stats_dialog_.OnMouseDown(px / dpi, py / dpi)) {
            if (stats_dialog_.TakeResetRequested() && session_) {
                session_->ResetLifetimeStats();
            }
            if (!stats_dialog_.IsOpen()) {
                CloseSecondaryHost(stats_host_);
            } else {
                RenderDialogHost(stats_host_, stats_dialog_);
            }
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (down && stats_dialog_.OnKeyDown(vk)) {
            CloseSecondaryHost(stats_host_);
        }
    };

    if (EnsureSecondaryHost(stats_host_, L"Statistics", 640, 420, std::move(cb), true, 580, 400)) {
        RenderDialogHost(stats_host_, stats_dialog_);
    }
}

void HarbourApp::OpenRssWindow() {
    if (rss_host_.active && rss_host_.window.Hwnd() != nullptr) {
        rss_host_.window.ShowAndRestore();
        SetForegroundWindow(rss_host_.window.Hwnd());
        rss_host_.window.RequestRedraw();
        return;
    }
    rss_dialog_.Open(snapshot_.get());
    ResetCursorBlink();

    Win32Callbacks cb = MakeBaseDialogCallbacks(rss_host_, rss_dialog_);
    cb.on_mouse_button = [this](MouseButton btn, bool down, float px, float py, bool, bool) {
        const float dpi = std::max(1.0F, rss_host_.window.DpiScale());
        if (btn == MouseButton::Right) {
            if (!down) {
                return;
            }
            if (!rss_dialog_.OnRightClick(px / dpi, py / dpi)) {
                return;
            }
            rss_host_.window.RequestRedraw();
            const auto* art = rss_dialog_.SelectedArticle();
            if (art == nullptr) {
                return;
            }
            HMENU menu = CreatePopupMenu();
            if (menu == nullptr) {
                return;
            }
            constexpr UINT kCmdDownload = 1;
            constexpr UINT kCmdOpen = 2;
            constexpr UINT kCmdCopy = 3;
            constexpr UINT kCmdToggleRead = 4;
            constexpr UINT kCmdCreateRule = 5;
            const bool has_url = !art->torrent_url.empty();
            const bool is_downloadable = RssDialog::IsDownloadableArticle(*art);
            if (is_downloadable) {
                AppendMenuW(menu, MF_STRING, kCmdDownload, L"Download Torrent");
            } else {
                AppendMenuW(menu, has_url ? MF_STRING : (MF_STRING | MF_GRAYED), kCmdOpen,
                            L"Open Link in Browser");
            }
            AppendMenuW(menu, has_url ? MF_STRING : (MF_STRING | MF_GRAYED), kCmdCopy,
                        L"Copy Link URL");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kCmdToggleRead,
                        is_downloadable
                            ? (art->downloaded ? L"Mark as Unread / Available"
                                               : L"Mark as Downloaded")
                            : (art->downloaded ? L"Mark as Unread" : L"Mark as Read"));
            AppendMenuW(menu, MF_STRING, kCmdCreateRule, L"Create Rule from Article...");

            POINT pt{static_cast<LONG>(px), static_cast<LONG>(py)};
            ClientToScreen(rss_host_.window.Hwnd(), &pt);
            const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0,
                                            rss_host_.window.Hwnd(), nullptr);
            DestroyMenu(menu);
            switch (cmd) {
            case kCmdDownload:
                rss_dialog_.QueueDownloadSelectedArticle();
                break;
            case kCmdOpen:
                rss_dialog_.QueueOpenSelectedArticle();
                break;
            case kCmdCopy:
                rss_dialog_.QueueCopySelectedArticleUrl();
                break;
            case kCmdToggleRead:
                rss_dialog_.QueueToggleSelectedArticleDownloaded();
                break;
            case kCmdCreateRule:
                rss_dialog_.StartRuleFromSelectedArticle();
                break;
            default:
                break;
            }
            ApplyPendingDialogSubmissions();
            ResetCursorBlink();
            rss_host_.window.RequestRedraw();
            return;
        }
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            rss_dialog_.OnMouseUp();
            rss_host_.window.RequestRedraw();
            return;
        }
        auto pick_folder = [this]() {
            return Win32Window::BrowseFolderDialog(rss_host_.window.Hwnd());
        };
        rss_dialog_.OnMouseDown(px / dpi, py / dpi, pick_folder);
        ApplyPendingDialogSubmissions();
        if (!rss_dialog_.IsOpen()) {
            CloseSecondaryHost(rss_host_);
            window_.RequestRedraw();
        } else {
            ResetCursorBlink();
            rss_host_.window.RequestRedraw();
        }
    };
    cb.on_mouse_wheel = [this](float delta_y, float, float, bool) {
        if (rss_dialog_.OnMouseWheel(delta_y)) {
            rss_host_.window.RequestRedraw();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        auto get_clip = [this]() { return Win32Window::GetClipboardText(rss_host_.window.Hwnd()); };
        auto set_clip = [this](std::string_view text) {
            Win32Window::SetClipboardText(rss_host_.window.Hwnd(), text);
        };
        if (rss_dialog_.OnKeyDown(vk, ctrl, shift, get_clip, set_clip)) {
            ApplyPendingDialogSubmissions();
            if (!rss_dialog_.IsOpen()) {
                CloseSecondaryHost(rss_host_);
                window_.RequestRedraw();
            } else {
                ResetCursorBlink();
                rss_host_.window.RequestRedraw();
            }
        }
    };
    cb.on_char = [this](std::uint32_t codepoint) {
        if (rss_dialog_.OnChar(codepoint)) {
            ResetCursorBlink();
            rss_host_.window.RequestRedraw();
        }
    };

    if (EnsureSecondaryHost(rss_host_, L"RSS Downloader", 880, 560, std::move(cb), true, 740,
                            500)) {
        RenderDialogHost(rss_host_, rss_dialog_);
    }
}

void HarbourApp::OpenSearchWindow() {
    if (!session_) {
        return;
    }
    if (search_host_.active && search_host_.window.Hwnd() != nullptr) {
        search_host_.window.ShowAndRestore();
        SetForegroundWindow(search_host_.window.Hwnd());
        search_host_.window.RequestRedraw();
        return;
    }
    search_dialog_.Open(snapshot_.get(), search_history_);
    ResetCursorBlink();
    auto submit = [this]() {
        ApplyPendingDialogSubmissions();
        if (!search_dialog_.IsOpen()) {
            CloseSecondaryHost(search_host_);
        } else {
            ResetCursorBlink();
            search_host_.window.RequestRedraw();
        }
    };
    auto cb = MakeBaseDialogCallbacks(search_host_, search_dialog_);
    cb.on_mouse_button = [this, submit](MouseButton btn, bool down, float px, float py, bool ctrl,
                                        bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (!down) {
            search_dialog_.OnMouseUp();
            search_host_.window.RequestRedraw();
            return;
        }
        const float dpi = std::max(1.0F, search_host_.window.DpiScale());
        search_dialog_.OnMouseDown(px / dpi, py / dpi, snapshot_.get(), search_host_.window.Hwnd(),
                                   ctrl, shift);
        submit();
    };
    cb.on_mouse_double_click = [this, submit](MouseButton btn, float px, float py) {
        if (btn == MouseButton::Left) {
            const float dpi = std::max(1.0F, search_host_.window.DpiScale());
            search_dialog_.OnDoubleClick(px / dpi, py / dpi);
            submit();
            return true;
        }
        return false;
    };
    cb.on_mouse_wheel = [this](float delta, float, float, bool) {
        search_dialog_.OnMouseWheel(delta);
        search_host_.window.RequestRedraw();
    };
    cb.on_key = [this, submit](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (!down) {
            return;
        }
        const auto hwnd = search_host_.window.Hwnd();
        const TextInputKeyCallbacks clip{
            [hwnd]() { return Win32Window::GetClipboardText(hwnd); },
            [hwnd](std::string_view text) { Win32Window::SetClipboardText(hwnd, text); }};
        if (search_dialog_.OnKeyDown(vk, ctrl, shift, clip)) {
            submit();
        }
    };
    if (EnsureSecondaryHost(search_host_, L"Search Torznab", 860, 540, std::move(cb), true, 640,
                            440)) {
        RenderDialogHost(search_host_, search_dialog_);
    } else {
        search_dialog_.Close();
    }
}

bool HarbourApp::ApplyPendingDialogSubmissions() {
    if (!session_) {
        return false;
    }
    bool settings_saved = false;
    if (auto sub = add_dialog_.TakeSubmission()) {
        session_->CancelMagnetMetadataPreview();
        last_magnet_preview_uri_.clear();
        auto add = [&]() -> Result<TorrentId> {
            if (sub->resolved_meta.has_value()) {
                return session_->AddTorrentMeta(std::move(*sub->resolved_meta), sub->save_dir,
                                                std::move(sub->priorities),
                                                std::move(sub->category), sub->auto_tmm,
                                                sub->start_paused, sub->completion_mode);
            }
            if (sub->is_magnet) {
                return session_->AddMagnet(sub->magnet_uri, sub->save_dir, std::move(sub->category),
                                           sub->auto_tmm, sub->start_paused, sub->completion_mode);
            }
            return session_->AddTorrentFile(sub->torrent_path, sub->save_dir,
                                            std::move(sub->priorities), std::move(sub->category),
                                            sub->auto_tmm, sub->start_paused, sub->completion_mode);
        };
        if (auto result = add()) {
            selected_ids_.clear();
            selected_ids_.insert(*result);
            if (!sub->auto_tmm && !sub->save_dir.empty()) {
                const auto dir = sub->save_dir.u8string();
                last_save_dir_.assign(dir.begin(), dir.end());
                SaveUiStateNow();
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
        if (lsub->mode == LabelDialogMode::Category) {
            session_->AddCategory(
                CategoryConfig{std::move(lsub->name), std::move(lsub->save_path)});
        } else if (lsub->mode == LabelDialogMode::Tag) {
            session_->AddGlobalTag(std::move(lsub->name));
        } else if (lsub->mode == LabelDialogMode::RenameTorrent) {
            session_->RenameTorrent(lsub->torrent_id, std::move(lsub->name));
        } else if (lsub->mode == LabelDialogMode::RenameFile && lsub->file_index.has_value()) {
            session_->RenameTorrentFile(lsub->torrent_id, *lsub->file_index, std::move(lsub->name));
        }
    }
    if (auto osub = options_dialog_.TakeSubmission()) {
        if (osub->is_batch) {
            for (TorrentId id : osub->batch_ids) {
                const TorrentSnapshot* cur_snap = nullptr;
                if (snapshot_) {
                    for (const auto& t : snapshot_->torrents) {
                        if (t.id == id) {
                            cur_snap = &t;
                            break;
                        }
                    }
                }
                if (osub->batch_download_limit_bps.has_value() ||
                    osub->batch_upload_limit_bps.has_value()) {
                    const std::uint64_t dl = osub->batch_download_limit_bps.value_or(
                        cur_snap != nullptr ? cur_snap->download_limit_bps : 0ULL);
                    const std::uint64_t ul = osub->batch_upload_limit_bps.value_or(
                        cur_snap != nullptr ? cur_snap->upload_limit_bps : 0ULL);
                    session_->SetTorrentRateLimits(id, dl, ul);
                }
                if (osub->batch_seed_ratio_override.has_value() ||
                    osub->batch_seed_time_override_minutes.has_value()) {
                    const double ratio = osub->batch_seed_ratio_override.value_or(
                        cur_snap != nullptr ? cur_snap->seed_ratio_override : -1.0);
                    const std::int32_t tmin = osub->batch_seed_time_override_minutes.value_or(
                        cur_snap != nullptr ? cur_snap->seed_time_override_minutes : -1);
                    session_->SetTorrentSeedingOverrides(id, ratio, tmin);
                }
            }
        } else if (osub->manual_peer.has_value()) {
            session_->AddTorrentPeer(osub->torrent_id, *osub->manual_peer);
        } else {
            session_->SetTorrentRateLimits(osub->torrent_id, osub->download_limit_bps,
                                           osub->upload_limit_bps);
            session_->SetTorrentSeedingOverrides(osub->torrent_id, osub->seed_ratio_override,
                                                 osub->seed_time_override_minutes);
            session_->SetSequential(osub->torrent_id, osub->sequential);
            session_->SetFirstLastPiecePriority(osub->torrent_id, osub->first_last_piece_priority);
            session_->SetSuperSeeding(osub->torrent_id, osub->super_seeding);
            session_->SetTorrentTrackers(osub->torrent_id, std::move(osub->trackers));
            session_->SetTorrentWebSeeds(osub->torrent_id, std::move(osub->web_seeds));
            if (osub->completion_mode_override.has_value()) {
                session_->SetTorrentCompletionMode(osub->torrent_id,
                                                   *osub->completion_mode_override);
            }
        }
    }
    if (auto cfg = settings_dialog_.TakeSavedSettings()) {
        const bool startup = settings_dialog_.AutoStartEnabled();
        if ((startup != IsAutoStartEnabled(portable_) ||
             (startup && close_to_tray_ != cfg->close_to_tray)) &&
            !SetAutoStartEnabled(startup, cfg->close_to_tray, portable_)) {
            window_.ShowTrayBalloon(L"Harbour", L"Could not update Windows startup settings.");
        }
        if (!window_.SetClipboardWatcherEnabled(cfg->clipboard_magnet_watcher)) {
            window_.ShowTrayBalloon(L"Harbour", L"Could not update clipboard monitoring.");
        }
        if (!cfg->clipboard_magnet_watcher) {
            last_clipboard_magnet_.clear();
        }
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
    if (auto action = search_dialog_.TakeAction()) {
        switch (action->type) {
        case SearchDialogAction::Type::Add:
            session_->UpsertSearchIndexer(std::move(action->indexer));
            break;
        case SearchDialogAction::Type::Remove:
            session_->RemoveSearchIndexer(std::move(action->id));
            break;
        case SearchDialogAction::Type::Test:
            session_->TestSearchIndexer(std::move(action->id));
            break;
        case SearchDialogAction::Type::Search:
            PushSearchHistory(search_history_, action->query);
            SaveUiStateNow();
            session_->StartTorznabSearch(std::move(action->query), std::move(action->category), {});
            break;
        case SearchDialogAction::Type::Clear:
            session_->ClearTorznabSearch();
            break;
        case SearchDialogAction::Type::ClearHistory:
            search_history_.clear();
            SaveUiStateNow();
            break;
        case SearchDialogAction::Type::Download:
            if (!action->ids.empty()) {
                for (auto& rid : action->ids) {
                    session_->DownloadSearchResult(std::move(rid), action->category,
                                                   action->paused);
                }
            } else if (!action->id.empty()) {
                session_->DownloadSearchResult(std::move(action->id), std::move(action->category),
                                               action->paused);
            }
            break;
        }
    }
    for (auto& act : rss_dialog_.TakeActions()) {
        switch (act.type) {
        case RssDialogAction::Type::AddFeed:
            session_->AddRssFeed(std::move(act.feed_url), act.refresh_minutes);
            break;
        case RssDialogAction::Type::RemoveFeed:
            session_->RemoveRssFeed(std::move(act.feed_url));
            break;
        case RssDialogAction::Type::RefreshFeed:
            session_->RefreshRssFeed(std::move(act.feed_url));
            break;
        case RssDialogAction::Type::RefreshAll:
            session_->RefreshAllRssFeeds();
            break;
        case RssDialogAction::Type::DownloadArticle:
            session_->DownloadRssArticle(std::move(act.feed_url), std::move(act.guid));
            break;
        case RssDialogAction::Type::OpenUrl: {
            std::string lower = act.text.substr(0, std::min<std::size_t>(8U, act.text.size()));
            for (char& ch : lower) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            if (lower.starts_with("http://") || lower.starts_with("https://") ||
                lower.starts_with("magnet:")) {
                HWND owner = rss_host_.active && rss_host_.window.Hwnd() != nullptr
                                 ? rss_host_.window.Hwnd()
                                 : window_.Hwnd();
                ShellExecuteW(owner, L"open", ToWide(act.text).c_str(), nullptr, nullptr,
                              SW_SHOWNORMAL);
            }
            break;
        }
        case RssDialogAction::Type::CopyText: {
            HWND owner = rss_host_.active && rss_host_.window.Hwnd() != nullptr
                             ? rss_host_.window.Hwnd()
                             : window_.Hwnd();
            Win32Window::SetClipboardText(owner, act.text);
            break;
        }
        case RssDialogAction::Type::SetArticleDownloaded:
            session_->SetRssArticleDownloaded(std::move(act.feed_url), std::move(act.guid),
                                              act.downloaded);
            break;
        case RssDialogAction::Type::UpsertRule:
            session_->UpsertRssRule(std::move(act.rule));
            break;
        case RssDialogAction::Type::RemoveRule:
            session_->RemoveRssRule(std::move(act.rule_name));
            break;
        }
    }
    return settings_saved;
}

} // namespace harbour
