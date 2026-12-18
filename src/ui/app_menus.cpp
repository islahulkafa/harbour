#include "ui/app.hpp"
#include "ui/app_helpers.hpp"

#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <shellapi.h>

namespace harbour {
using namespace ui_detail;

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
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("Exit", 503, IconId::PauseCircle)};
    } else if (menu_idx == 1) {
        const bool has_sel = !selected_ids_.empty();
        context_menu_items_ = {
            ContextMenuItem::Action("Resume", 1, IconId::Play),
            ContextMenuItem::Action("Pause", 2, IconId::Pause),
            ContextMenuItem::Action("Force Recheck", 3, IconId::Refresh),
            ContextMenuItem::Action("Force Reannounce", 4, IconId::Activity),
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("Remove...", 10, IconId::Trash),
            ContextMenuItem::Action("Remove + Delete Data...", 11, IconId::Trash, true)};
        for (auto& item : context_menu_items_) {
            if (!item.is_separator) {
                item.enabled = has_sel;
            }
        }
    } else if (menu_idx == 2) {
        context_menu_items_ = {
            ContextMenuItem::Check("Show Left Sidebar", 510, sidebar_visible_),
            ContextMenuItem::Check("Show Bottom Inspector", 511, inspector_open_),
            ContextMenuItem::Check("Execution Log", 512,
                                   inspector_open_ && inspector_tab_ == InspectorTab::Log),
            ContextMenuItem::Action("Statistics... (Ctrl+I)", 513, IconId::BarChart)};
    } else if (menu_idx == 3) {
        const PostDownloadAction cur_pdl = post_dl_sm_.Action();
        context_menu_items_ = {
            ContextMenuItem::Action("Create Torrent... (Ctrl+N)", 502, IconId::Plus),
            ContextMenuItem::Action("Search Torznab... (Ctrl+K)", 536, IconId::Search),
            ContextMenuItem::Action("RSS Downloader... (Ctrl+R)", 535, IconId::Activity),
            ContextMenuItem::Action("Settings... (Ctrl+,)", 520, IconId::Settings),
            ContextMenuItem::Separator(),
            ContextMenuItem::Check("On Complete: Do Nothing", 580,
                                   cur_pdl == PostDownloadAction::None),
            ContextMenuItem::Check("On Complete: Exit Harbour", 581,
                                   cur_pdl == PostDownloadAction::ExitHarbour),
            ContextMenuItem::Check("On Complete: Sleep System", 582,
                                   cur_pdl == PostDownloadAction::Sleep),
            ContextMenuItem::Check("On Complete: Hibernate System", 583,
                                   cur_pdl == PostDownloadAction::Hibernate),
            ContextMenuItem::Check("On Complete: Shutdown System", 584,
                                   cur_pdl == PostDownloadAction::Shutdown)};
    } else {
        context_menu_items_ = {
            ContextMenuItem::Action("Check for Updates...",
                                    static_cast<int>(ContextAction::CheckForUpdates),
                                    IconId::Refresh),
            ContextMenuItem::Action("Open Crash Dumps Folder",
                                    static_cast<int>(ContextAction::OpenCrashDumpsFolder),
                                    IconId::Folder),
            ContextMenuItem::Separator(),
            ContextMenuItem::Action("About Harbour", 530, IconId::Info)};
    }

    context_menu_scroll_y_ = 0.0F;
    LayoutContextMenu(context_menu_items_, context_menu_rect_, anchor.left(), anchor.bottom(),
                      logical_w, logical_h, font_body_, 210.0F, &context_menu_content_h_);
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OpenHeaderColumnMenu(float x, float y) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    context_menu_items_.clear();
    for (std::size_t col = 0; col < kTableHeaders.size(); ++col) {
        if (col == kTableNameColumn) {
            continue;
        }
        const int action =
            static_cast<int>(ContextAction::ToggleColumnBase) + static_cast<int>(col);
        context_menu_items_.push_back(
            ContextMenuItem::Check(std::string(kTableHeaders[col]), action, visible_cols_[col]));
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Action(
        "Reset Columns", static_cast<int>(ContextAction::ResetColumnWidths), IconId::Refresh));
    context_menu_scroll_y_ = 0.0F;
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h,
                      font_body_, 196.0F, &context_menu_content_h_);
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OpenSpeedLimitMenu(float x, float y, bool upload_focus) {
    if (!session_) {
        return;
    }
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float logical_w = static_cast<float>(backend_.Width()) / dpi;
    const float logical_h = static_cast<float>(backend_.Height()) / dpi;

    const auto cur = session_->CurrentSettings();
    const bool alt_on = snapshot_ && snapshot_->alt_speed_active;
    const std::uint64_t cur_bps = upload_focus ? cur.upload_limit_bps : cur.download_limit_bps;
    const int base = upload_focus ? static_cast<int>(ContextAction::SetUlLimitBase)
                                  : static_cast<int>(ContextAction::SetDlLimitBase);
    const std::string_view prefix = upload_focus ? "Upload: " : "Download: ";

    static constexpr std::array<std::pair<std::string_view, std::uint64_t>, 6> kPresets{{
        {"Unlimited", 0ULL},
        {"256 KiB/s", 256ULL * 1024ULL},
        {"512 KiB/s", 512ULL * 1024ULL},
        {"1 MiB/s", 1024ULL * 1024ULL},
        {"5 MiB/s", 5ULL * 1024ULL * 1024ULL},
        {"10 MiB/s", 10ULL * 1024ULL * 1024ULL},
    }};

    context_menu_items_.clear();
    for (std::size_t i = 0; i < kPresets.size(); ++i) {
        context_menu_items_.push_back(
            ContextMenuItem::Check(std::string(prefix) + std::string(kPresets[i].first),
                                   base + static_cast<int>(i), cur_bps == kPresets[i].second));
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Check(
        "Alternative Speed Limits", static_cast<int>(ContextAction::ToggleAltSpeed), alt_on));
    context_menu_items_.push_back(ContextMenuItem::Action(
        "Speed Settings...", static_cast<int>(ContextAction::OpenSpeedSettings), IconId::Settings));

    context_menu_scroll_y_ = 0.0F;
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h,
                      font_body_, 216.0F, &context_menu_content_h_);
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::OpenRowContextMenu(float x, float y) {
    const TorrentSnapshot* sel = snapshot_ ? PrimarySelectedTorrent(*snapshot_) : nullptr;
    const bool is_seq = sel != nullptr && sel->sequential;
    const bool is_first_last = sel != nullptr && sel->first_last_piece_priority;
    const bool is_super = sel != nullptr && sel->super_seeding;
    const bool is_auto_tmm = sel != nullptr && sel->auto_tmm;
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
        ContextMenuItem::Action("Scrape Trackers", 17, IconId::Globe),
        ContextMenuItem::Check("Sequential order", 5, is_seq),
        ContextMenuItem::Check("First and last pieces first", 13, is_first_last),
        ContextMenuItem::Check("Super seeding mode", 14, is_super),
        ContextMenuItem::Check("Automatic Torrent Management", 18, is_auto_tmm),
        ContextMenuItem::Separator(),
        ContextMenuItem::Action("Rename...", 15, IconId::FileText),
        ContextMenuItem::Action("Export .torrent...", 16, IconId::PackagePlus),
        ContextMenuItem::Action("Move Storage...", 6, IconId::Folder),
        ContextMenuItem::Action("Open Save Folder", 7, IconId::Folder),
        ContextMenuItem::Action(
            selected_ids_.size() > 1U
                ? ("Batch Options (" + std::to_string(selected_ids_.size()) + ")...")
                : "Torrent Options...",
            12, IconId::Settings),
        ContextMenuItem::Separator(),
        ContextMenuItem::Check("Category: None", 200, sel != nullptr && sel->category.empty()),
    };
    for (std::size_t i = 0; i < cur_cfg.categories.size() && i < 20U; ++i) {
        const auto& name = cur_cfg.categories[i].name;
        context_categories_.push_back(name);
        context_menu_items_.push_back(
            ContextMenuItem::Check("Category: " + name, static_cast<int>(201U + i),
                                   sel != nullptr && sel->category == name));
    }
    if (!cur_cfg.tags.empty()) {
        context_menu_items_.push_back(ContextMenuItem::Separator());
        for (std::size_t i = 0; i < cur_cfg.tags.size() && i < 20U; ++i) {
            const auto& tag = cur_cfg.tags[i];
            context_tags_.push_back(tag);
            const bool has_tag =
                sel != nullptr && std::ranges::find(sel->tags, tag) != sel->tags.end();
            context_menu_items_.push_back(
                ContextMenuItem::Check("Tag: " + tag, static_cast<int>(300U + i), has_tag));
        }
    }
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Action("Copy Magnet Link", 8, IconId::Magnet));
    context_menu_items_.push_back(ContextMenuItem::Action("Copy Info Hash", 9, IconId::Copy));
    context_menu_items_.push_back(ContextMenuItem::Separator());
    context_menu_items_.push_back(ContextMenuItem::Action("Remove...", 10, IconId::Trash));
    context_menu_items_.push_back(
        ContextMenuItem::Action("Remove + Delete Data...", 11, IconId::Trash, true));
    context_menu_scroll_y_ = 0.0F;
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h,
                      font_body_, 224.0F, &context_menu_content_h_);
    context_menu_open_ = true;
    context_menu_reveal_.Snap(0.0F);
    context_menu_reveal_.SetTarget(1.0F);
}

void HarbourApp::ExecuteContextAction(int action) {
    if (!session_) {
        return;
    }
    switch (static_cast<ContextAction>(action)) {
    case ContextAction::Resume:
        ResumeSelected();
        return;
    case ContextAction::Pause:
        PauseSelected();
        return;
    case ContextAction::ForceRecheck:
        for (TorrentId id : selected_ids_) {
            session_->ForceRecheck(id);
        }
        return;
    case ContextAction::ForceReannounce:
        for (TorrentId id : selected_ids_) {
            session_->ForceReannounce(id);
        }
        return;
    case ContextAction::ForceScrape:
        for (TorrentId id : selected_ids_) {
            session_->ForceScrape(id);
        }
        return;
    case ContextAction::ToggleSequential:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                const bool next = !sel->sequential;
                for (TorrentId id : selected_ids_) {
                    session_->SetSequential(id, next);
                }
            }
        }
        return;
    case ContextAction::MoveStorage:
        if (auto dir = Win32Window::BrowseFolderDialog(window_.Hwnd())) {
            for (TorrentId id : selected_ids_) {
                session_->MoveStorage(id, *dir);
            }
        }
        return;
    case ContextAction::OpenSaveFolder:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                ShellExecuteW(window_.Hwnd(), L"open", ToWide(sel->save_path).c_str(), nullptr,
                              nullptr, SW_SHOWNORMAL);
            }
        }
        return;
    case ContextAction::CopyMagnetLink:
        if (snapshot_) {
            std::vector<std::string_view> items;
            for (const auto& t : snapshot_->torrents) {
                if (selected_ids_.contains(t.id) && !t.magnet_uri.empty()) {
                    items.push_back(t.magnet_uri);
                }
            }
            const std::string joined = JoinSelectedStrings(items);
            if (!joined.empty()) {
                Win32Window::SetClipboardText(window_.Hwnd(), joined);
            }
        }
        return;
    case ContextAction::CopyInfoHash:
        if (snapshot_) {
            std::vector<std::string_view> items;
            for (const auto& t : snapshot_->torrents) {
                if (selected_ids_.contains(t.id) && !t.info_hash_hex.empty()) {
                    items.push_back(t.info_hash_hex);
                }
            }
            const std::string joined = JoinSelectedStrings(items);
            if (!joined.empty()) {
                Win32Window::SetClipboardText(window_.Hwnd(), joined);
            }
        }
        return;
    case ContextAction::Remove:
        OpenRemoveWindow(false);
        return;
    case ContextAction::RemoveDeleteData:
        OpenRemoveWindow(true);
        return;
    case ContextAction::TorrentOptions:
        OpenOptionsWindow();
        return;
    case ContextAction::ToggleFirstLast:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                const bool next = !sel->first_last_piece_priority;
                for (TorrentId id : selected_ids_) {
                    session_->SetFirstLastPiecePriority(id, next);
                }
            }
        }
        return;
    case ContextAction::ToggleSuperSeeding:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                const bool next = !sel->super_seeding;
                for (TorrentId id : selected_ids_) {
                    session_->SetSuperSeeding(id, next);
                }
            }
        }
        return;
    case ContextAction::ToggleAutoTmm:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                const bool next = !sel->auto_tmm;
                for (TorrentId id : selected_ids_) {
                    session_->SetTorrentAutoTmm(id, next);
                }
            }
        }
        return;
    case ContextAction::RenameTorrent:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                OpenRenameWindow(sel->id, sel->name);
            }
        }
        return;
    case ContextAction::ExportTorrent:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                auto bytes = session_->ExportTorrentBytes(sel->id);
                if (bytes.has_value()) {
                    const std::string fallback = sel->name.empty() ? "torrent" : sel->name;
                    const std::wstring default_w(fallback.begin(), fallback.end());
                    if (auto out_path =
                            Win32Window::SaveTorrentFileDialog(window_.Hwnd(), default_w)) {
                        std::ofstream out(*out_path, std::ios::binary | std::ios::trunc);
                        if (out.is_open()) {
                            out.write(reinterpret_cast<const char*>(bytes->data()),
                                      static_cast<std::streamsize>(bytes->size()));
                        }
                    }
                }
            }
        }
        return;
    case ContextAction::RenameFile:
        if (snapshot_ && context_file_index_.has_value()) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_);
                sel != nullptr && *context_file_index_ < sel->files.size()) {
                OpenRenameWindow(sel->id, sel->files[*context_file_index_].relative_path,
                                 context_file_index_);
            }
        }
        return;
    case ContextAction::OpenContentFile:
        if (snapshot_ && context_file_index_.has_value()) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                OpenContentFile(*sel, *context_file_index_, false);
            }
        }
        return;
    case ContextAction::RevealContentFile:
        if (snapshot_ && context_file_index_.has_value()) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                OpenContentFile(*sel, *context_file_index_, true);
            }
        }
        return;
    case ContextAction::BanPeerIp:
        if (!context_peer_address_.empty()) {
            std::string ip_only = ExtractIpFromEndpointString(context_peer_address_);
            if (!ip_only.empty()) {
                session_->BanPeerIp(std::move(ip_only));
            }
        }
        return;
    case ContextAction::CopyPeerIp:
        if (!context_peer_address_.empty()) {
            Win32Window::SetClipboardText(window_.Hwnd(), context_peer_address_);
        }
        return;
    case ContextAction::CopyTrackerUrl:
        if (!context_tracker_url_.empty()) {
            Win32Window::SetClipboardText(window_.Hwnd(), context_tracker_url_);
        }
        return;
    case ContextAction::CopyAllTrackerUrls:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                std::vector<std::string_view> urls;
                urls.reserve(sel->trackers.size());
                for (const auto& tr : sel->trackers) {
                    if (!tr.url.empty()) {
                        urls.push_back(tr.url);
                    }
                }
                const std::string joined = JoinSelectedStrings(urls);
                if (!joined.empty()) {
                    Win32Window::SetClipboardText(window_.Hwnd(), joined);
                }
            }
        }
        return;
    case ContextAction::RemoveTracker:
        if (snapshot_ && !context_tracker_url_.empty()) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                std::vector<std::vector<std::string>> tiers;
                for (const auto& tr : sel->trackers) {
                    if (!tr.url.empty() && tr.url != context_tracker_url_) {
                        tiers.push_back({tr.url});
                    }
                }
                session_->SetTorrentTrackers(sel->id, std::move(tiers));
            }
        }
        return;
    case ContextAction::EditTrackers:
        OpenOptionsWindow(TorrentOptionsDialog::Tab::Trackers);
        return;
    case ContextAction::CopyWebSeedUrl:
        if (!context_webseed_url_.empty()) {
            Win32Window::SetClipboardText(window_.Hwnd(), context_webseed_url_);
        }
        return;
    case ContextAction::CopyAllWebSeedUrls:
        if (snapshot_) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                std::vector<std::string_view> urls;
                urls.reserve(sel->web_seeds.size());
                for (const auto& ws : sel->web_seeds) {
                    if (!ws.url.empty()) {
                        urls.push_back(ws.url);
                    }
                }
                const std::string joined = JoinSelectedStrings(urls);
                if (!joined.empty()) {
                    Win32Window::SetClipboardText(window_.Hwnd(), joined);
                }
            }
        }
        return;
    case ContextAction::RemoveWebSeed:
        if (snapshot_ && !context_webseed_url_.empty()) {
            if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
                std::vector<std::string> urls;
                for (const auto& ws : sel->web_seeds) {
                    if (!ws.url.empty() && ws.url != context_webseed_url_) {
                        urls.push_back(ws.url);
                    }
                }
                session_->SetTorrentWebSeeds(sel->id, std::move(urls));
            }
        }
        return;
    case ContextAction::EditWebSeeds:
        OpenOptionsWindow(TorrentOptionsDialog::Tab::WebSeeds);
        return;
    case ContextAction::ResetColumnWidths:
        custom_col_widths_.fill(0.0F);
        column_order_ = kDefaultColumnOrder;
        SaveUiStateNow();
        return;
    case ContextAction::FileAddTorrent:
        if (auto path = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
            OpenTorrentFromPath(*path);
        }
        return;
    case ContextAction::FileAddMagnet: {
        const std::string clip = Win32Window::GetClipboardText(window_.Hwnd());
        const std::string prefill = clip.starts_with("magnet:") ? clip : std::string{};
        OpenMagnetWindow(prefill);
        return;
    }
    case ContextAction::FileCreateTorrent:
        OpenCreateTorrentWindow();
        return;
    case ContextAction::FileExit:
        allow_background_quit_ = true;
        window_.RequestQuit();
        return;
    case ContextAction::ViewSidebar:
        sidebar_visible_ = !sidebar_visible_;
        RebuildLayout();
        return;
    case ContextAction::ViewInspector:
        inspector_open_ = !inspector_open_;
        RebuildLayout();
        return;
    case ContextAction::ViewExecutionLog:
        inspector_open_ = true;
        inspector_tab_ = InspectorTab::Log;
        inspector_scroll_.offset_y = 0.0F;
        RebuildLayout();
        return;
    case ContextAction::ViewStatistics:
        OpenStatisticsWindow();
        return;
    case ContextAction::ExpandAllContent:
        content_tree_.ExpandAll();
        return;
    case ContextAction::CollapseAllContent:
        content_tree_.CollapseAll();
        return;
    case ContextAction::OpenSettings:
        OpenSettingsWindow();
        return;
    case ContextAction::OpenSpeedSettings:
        OpenSettingsWindow(2);
        return;
    case ContextAction::ToggleAltSpeed: {
        const bool cur_alt = snapshot_ && snapshot_->alt_speed_active;
        session_->SetAltSpeedEnabled(!cur_alt);
        return;
    }
    case ContextAction::OpenAbout:
        OpenAboutWindow();
        return;
    case ContextAction::CheckForUpdates: {
        std::optional<GitHubReleaseInfo> cached;
        {
            std::scoped_lock lock(startup_update_mutex_);
            cached = available_update_;
        }
        OpenUpdateWindow(std::move(cached));
        return;
    }
    case ContextAction::OpenCrashDumpsFolder: {
        const std::filesystem::path crashes_dir = state_dir_ / "crashes";
        std::error_code ec;
        std::filesystem::create_directories(crashes_dir, ec);
        ShellExecuteW(window_.Hwnd(), L"open", crashes_dir.wstring().c_str(), nullptr, nullptr,
                      SW_SHOWNORMAL);
        return;
    }
    case ContextAction::OpenSearch:
        OpenSearchWindow();
        return;
    case ContextAction::OpenRssDownloader:
        OpenRssWindow();
        return;
    case ContextAction::CategoryNone:
        for (TorrentId id : selected_ids_) {
            session_->SetTorrentCategory(id, {});
        }
        return;
    default:
        break;
    }

    if (action == 600) {
        if (!context_sidebar_label_.empty()) {
            if (active_filter_ == SidebarFilter::Category &&
                active_category_ == context_sidebar_label_) {
                active_filter_ = SidebarFilter::All;
                active_category_.clear();
            }
            session_->RemoveCategory(context_sidebar_label_);
            context_sidebar_label_.clear();
        }
        return;
    }
    if (action == 601) {
        if (!context_sidebar_label_.empty()) {
            if (active_filter_ == SidebarFilter::Tag && active_tag_ == context_sidebar_label_) {
                active_filter_ = SidebarFilter::All;
                active_tag_.clear();
            }
            session_->RemoveGlobalTag(context_sidebar_label_);
            context_sidebar_label_.clear();
        }
        return;
    }

    if (action >= static_cast<int>(ContextAction::MoveQueueTop) &&
        action <= static_cast<int>(ContextAction::MoveQueueBottom)) {
        const auto mv =
            static_cast<QueueMove>(action - static_cast<int>(ContextAction::MoveQueueTop));
        for (TorrentId id : selected_ids_) {
            session_->MoveTorrentQueue(id, mv);
        }
    } else if (action >= static_cast<int>(ContextAction::ToggleColumnBase) &&
               action <= static_cast<int>(ContextAction::ToggleColumnLast) &&
               action != static_cast<int>(ContextAction::ToggleColumnBase) + 1) {
        const auto col =
            static_cast<std::size_t>(action - static_cast<int>(ContextAction::ToggleColumnBase));
        visible_cols_[col] = !visible_cols_[col];
    } else if (action >= static_cast<int>(ContextAction::CategoryBase) &&
               action < static_cast<int>(ContextAction::CategoryBase) +
                            static_cast<int>(context_categories_.size())) {
        const std::string& cat = context_categories_[static_cast<std::size_t>(
            action - static_cast<int>(ContextAction::CategoryBase))];
        for (TorrentId id : selected_ids_) {
            session_->SetTorrentCategory(id, cat);
        }
    } else if (action >= static_cast<int>(ContextAction::TagBase) &&
               action < static_cast<int>(ContextAction::TagBase) +
                            static_cast<int>(context_tags_.size()) &&
               snapshot_) {
        const std::string& tag = context_tags_[static_cast<std::size_t>(
            action - static_cast<int>(ContextAction::TagBase))];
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
    } else if (action >= static_cast<int>(ContextAction::SetDlLimitBase) &&
               action < static_cast<int>(ContextAction::SetDlLimitBase) + 6) {
        static constexpr std::array<std::uint64_t, 6> kPresetBps{
            0ULL,
            256ULL * 1024ULL,
            512ULL * 1024ULL,
            1024ULL * 1024ULL,
            5ULL * 1024ULL * 1024ULL,
            10ULL * 1024ULL * 1024ULL,
        };
        const auto idx =
            static_cast<std::size_t>(action - static_cast<int>(ContextAction::SetDlLimitBase));
        session_->SetGlobalRateLimits(kPresetBps[idx], std::nullopt);
    } else if (action >= static_cast<int>(ContextAction::SetUlLimitBase) &&
               action < static_cast<int>(ContextAction::SetUlLimitBase) + 6) {
        static constexpr std::array<std::uint64_t, 6> kPresetBps{
            0ULL,
            256ULL * 1024ULL,
            512ULL * 1024ULL,
            1024ULL * 1024ULL,
            5ULL * 1024ULL * 1024ULL,
            10ULL * 1024ULL * 1024ULL,
        };
        const auto idx =
            static_cast<std::size_t>(action - static_cast<int>(ContextAction::SetUlLimitBase));
        session_->SetGlobalRateLimits(std::nullopt, kPresetBps[idx]);
    } else if (action >= static_cast<int>(ContextAction::PostDlBase) &&
               action <= static_cast<int>(ContextAction::PostDlBase) + 4) {
        const auto act =
            static_cast<PostDownloadAction>(action - static_cast<int>(ContextAction::PostDlBase));
        post_dl_sm_.SetAction(act);
    }
}

} // namespace harbour
