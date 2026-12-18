#include "ui/app.hpp"
#include "ui/app_helpers.hpp"

#include "ui/layout/table_model.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <ctime>
#include <format>
#include <fstream>
#include <shellapi.h>

namespace harbour {
using namespace ui_detail;

void HarbourApp::OnMouseMove(float phys_x, float phys_y) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    mouse_x_ = phys_x / dpi;
    mouse_y_ = phys_y / dpi;

    if (resizing_col_.has_value()) {
        const float delta = mouse_x_ - resize_start_x_;
        ResizeTableColumnOrdered(custom_col_widths_, col_widths_, column_order_, *resizing_col_,
                                 resize_start_width_ + delta,
                                 std::max(0.0F, table_rect_.width() - 8.0F));
        window_.SetCursorShape(CursorShape::SizeWE);
        window_.RequestRedraw();
        return;
    }

    if (dragging_col_.has_value()) {
        if (!col_drag_active_ && std::abs(mouse_x_ - col_drag_start_x_) >= 5.0F) {
            col_drag_active_ = true;
        }
        if (col_drag_active_) {
            const float local_x = mouse_x_ - (table_rect_.left() + 4.0F);
            const auto drop = ComputeColumnDropTarget(local_x, col_widths_, column_order_);
            col_drop_slot_ = drop.visual_slot;
            col_drop_indicator_x_ = drop.indicator_x;
            window_.SetCursorShape(CursorShape::Hand);
            window_.RequestRedraw();
        }
        return;
    }

    if (split_.dragging) {
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        const float avail_h =
            std::max(0.0F, logical_h - menubar_rect_.height() - toolbar_rect_.height() -
                               statusbar_rect_.height() - inspector_tab_strip_rect_.height());
        split_.UpdateDrag(mouse_y_, avail_h);
        RebuildLayout();
    }

    if (search_input_.mouse_selecting &&
        HandleTextInputMouseMove(search_input_, search_rect_, font_small_, mouse_x_, true, true)) {
        window_.RequestRedraw();
        return;
    }
    if (log_filter_input_.mouse_selecting &&
        HandleTextInputMouseMove(log_filter_input_, log_filter_rect_, font_small_, mouse_x_, true,
                                 true)) {
        window_.RequestRedraw();
        return;
    }
    if (content_filter_input_.mouse_selecting &&
        HandleTextInputMouseMove(content_filter_input_, content_filter_rect_, font_small_, mouse_x_,
                                 true, true)) {
        window_.RequestRedraw();
        return;
    }

    auto to_ui = [](SkRect r) { return UiRect{r.left(), r.top(), r.width(), r.height()}; };
    if (table_scroll_.scrollbar_dragging) {
        table_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(to_ui(table_body_rect_)),
                                          mouse_y_);
        window_.RequestRedraw();
        return;
    }
    if (sidebar_scroll_.scrollbar_dragging) {
        sidebar_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(to_ui(sidebar_rect_)),
                                            mouse_y_);
        window_.RequestRedraw();
        return;
    }
    if (inspector_scroll_.scrollbar_dragging) {
        inspector_scroll_.UpdateScrollbarDrag(
            ScrollState::ScrollbarTrackRect(to_ui(inspector_scroll_rect_)), mouse_y_);
        window_.RequestRedraw();
        return;
    }

    if (context_menu_open_ && context_menu_rect_.contains(mouse_x_, mouse_y_)) {
        context_menu_kbd_idx_.reset();
    }
    if (active_dropdown_.open && active_dropdown_.popup_rect.Contains(mouse_x_, mouse_y_)) {
        dropdown_kbd_idx_.reset();
    }
    if (context_menu_open_ && open_menu_idx_.has_value()) {
        for (std::size_t i = 0; i < menu_item_rects_.size(); ++i) {
            if (menu_item_rects_[i].contains(mouse_x_, mouse_y_) && i != *open_menu_idx_) {
                OpenMenuDropdown(i);
                break;
            }
        }
    }
    if (context_menu_open_ || active_dropdown_.open) {
        UpdateMainCursor();
        window_.RequestRedraw();
        return;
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
         mouse_y_ >= table_rect_.top() + TableTopOffset() &&
         mouse_y_ < table_rect_.top() + TableTopOffset() + kTableHeaderH &&
         HitTestColumnDividerOrdered(mouse_x_ - (table_rect_.left() + 4.0F), col_widths_,
                                     column_order_)
             .has_value())) {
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
    if (!search_rect_.isEmpty() && search_rect_.contains(mouse_x_, mouse_y_)) {
        window_.SetCursorShape((!search_input_.text.empty() &&
                                SearchInputClearRect(search_rect_).contains(mouse_x_, mouse_y_))
                                   ? CursorShape::Hand
                                   : CursorShape::IBeam);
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
        status_alt_btn_rect_.contains(mouse_x_, mouse_y_) ||
        status_update_btn_rect_.contains(mouse_x_, mouse_y_) ||
        (post_dl_sm_.IsCountdownActive() && (post_dl_exec_btn_.contains(mouse_x_, mouse_y_) ||
                                             post_dl_cancel_btn_.contains(mouse_x_, mouse_y_)))) {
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
    if (table_rect_.contains(mouse_x_, mouse_y_) &&
        mouse_y_ >= table_rect_.top() + TableTopOffset() &&
        mouse_y_ < table_rect_.top() + TableTopOffset() + kTableHeaderH) {
        const float local_x = mouse_x_ - (table_rect_.left() + 4.0F);
        window_.SetCursorShape(
            HitTestColumnDividerOrdered(local_x, col_widths_, column_order_).has_value()
                ? CursorShape::SizeWE
                : CursorShape::Hand);
        return;
    }
    if (inspector_open_ && inspector_rect_.contains(mouse_x_, mouse_y_)) {
        if (inspector_tab_ == InspectorTab::Content) {
            if (!content_filter_rect_.isEmpty() &&
                content_filter_rect_.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(
                    (!content_filter_input_.text.empty() &&
                     SearchInputClearRect(content_filter_rect_).contains(mouse_x_, mouse_y_))
                        ? CursorShape::Hand
                        : CursorShape::IBeam);
                return;
            }
            if (content_all_btn_.contains(mouse_x_, mouse_y_) ||
                content_none_btn_.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        if (inspector_tab_ == InspectorTab::Log) {
            if (!log_filter_rect_.isEmpty() && log_filter_rect_.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(
                    (!log_filter_input_.text.empty() &&
                     SearchInputClearRect(log_filter_rect_).contains(mouse_x_, mouse_y_))
                        ? CursorShape::Hand
                        : CursorShape::IBeam);
                return;
            }
            if (log_info_btn_.contains(mouse_x_, mouse_y_) ||
                log_warn_btn_.contains(mouse_x_, mouse_y_) ||
                log_error_btn_.contains(mouse_x_, mouse_y_) ||
                log_copy_btn_.contains(mouse_x_, mouse_y_) ||
                log_save_btn_.contains(mouse_x_, mouse_y_) ||
                log_clear_btn_.contains(mouse_x_, mouse_y_)) {
                window_.SetCursorShape(CursorShape::Hand);
                return;
            }
        }
        if (inspector_tab_ == InspectorTab::Speed &&
            (speed_global_btn_.contains(mouse_x_, mouse_y_) ||
             (speed_selected_btn_.contains(mouse_x_, mouse_y_) && snapshot_ &&
              PrimarySelectedTorrent(*snapshot_) != nullptr))) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
        if (inspector_tab_ == InspectorTab::Peers || inspector_tab_ == InspectorTab::Trackers ||
            inspector_tab_ == InspectorTab::HttpSources) {
            for (const auto& r : inspector_col_rects_) {
                if (r.contains(mouse_x_, mouse_y_)) {
                    window_.SetCursorShape(CursorShape::Hand);
                    return;
                }
            }
        }
        if (inspector_tab_ == InspectorTab::General &&
            (inspector_seq_checkbox_rect_.contains(mouse_x_, mouse_y_) ||
             inspector_first_last_rect_.contains(mouse_x_, mouse_y_) ||
             inspector_super_seed_rect_.contains(mouse_x_, mouse_y_))) {
            window_.SetCursorShape(CursorShape::Hand);
            return;
        }
        if (inspector_tab_ == InspectorTab::Content &&
            inspector_scroll_rect_.contains(mouse_x_, mouse_y_)) {
            for (const auto& r : file_chevron_rects_) {
                if (r.contains(mouse_x_, mouse_y_)) {
                    window_.SetCursorShape(CursorShape::Hand);
                    return;
                }
            }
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

void HarbourApp::OnMouseButton(MouseButton btn, bool down, float phys_x, float phys_y, bool ctrl,
                               bool shift) {
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float x = phys_x / dpi;
    const float y = phys_y / dpi;
    mouse_x_ = x;
    mouse_y_ = y;

    if (down && hovered_tooltip_.has_value()) {
        hovered_tooltip_.reset();
        window_.CancelHoverTimer();
        tooltip_fade_.Snap(0.0F);
    }

    if (!down) {
        if (resizing_col_.has_value()) {
            resizing_col_.reset();
            SaveUiStateNow();
            window_.SetCursorShape(CursorShape::Arrow);
            window_.RequestRedraw();
        }
        if (dragging_col_.has_value()) {
            const std::size_t col = *dragging_col_;
            const bool dragged = col_drag_active_;
            dragging_col_.reset();
            col_drag_active_ = false;
            if (dragged) {
                ReorderColumn(column_order_, col, col_drop_slot_);
                SaveUiStateNow();
            } else {
                if (sort_column_ == col) {
                    sort_ascending_ = !sort_ascending_;
                } else {
                    sort_column_ = col;
                    sort_ascending_ = true;
                }
            }
            window_.SetCursorShape(CursorShape::Arrow);
            window_.RequestRedraw();
        }
        if (split_.dragging) {
            split_.EndDrag();
            window_.SetCursorShape(CursorShape::Arrow);
            window_.RequestRedraw();
        }
        if (search_input_.mouse_selecting || log_filter_input_.mouse_selecting ||
            content_filter_input_.mouse_selecting) {
            search_input_.mouse_selecting = false;
            log_filter_input_.mouse_selecting = false;
            content_filter_input_.mouse_selecting = false;
        }
        if (table_scroll_.scrollbar_dragging || sidebar_scroll_.scrollbar_dragging ||
            inspector_scroll_.scrollbar_dragging) {
            table_scroll_.EndScrollbarDrag();
            sidebar_scroll_.EndScrollbarDrag();
            inspector_scroll_.EndScrollbarDrag();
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
            active_dropdown_.options = {"All",     "Name",      "Category", "Tag",
                                        "Tracker", "Save Path", "Hash"};
            LayoutDropdownPopup(active_dropdown_,
                                UiRect{filter_by_btn_rect_.left(), filter_by_btn_rect_.top(),
                                       filter_by_btn_rect_.width(), filter_by_btn_rect_.height()},
                                logical_w, logical_h, 24.0F, 110.0F);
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
                           dropdown_file_torrent_id_.has_value() &&
                           !dropdown_file_indices_.empty()) {
                    const TorrentId tid = *dropdown_file_torrent_id_;
                    for (const auto& t : snapshot_->torrents) {
                        if (t.id == tid) {
                            std::vector<FilePriority> updated;
                            updated.reserve(t.files.size());
                            for (const auto& f : t.files) {
                                updated.push_back(f.priority);
                            }
                            static constexpr std::array<FilePriority, 4> kPrios{
                                FilePriority::Skip, FilePriority::Normal, FilePriority::High,
                                FilePriority::Low};
                            if (*hit < kPrios.size()) {
                                for (const std::size_t idx : dropdown_file_indices_) {
                                    if (idx < updated.size()) {
                                        updated[idx] = kPrios[*hit];
                                    }
                                }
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
        if (context_menu_rect_.contains(x, y)) {
            for (auto& item : context_menu_items_) {
                SkRect ir = item.rect;
                ir.offset(0.0F, -context_menu_scroll_y_);
                if (!item.is_separator && item.enabled && ir.contains(x, y)) {
                    ExecuteContextAction(item.action);
                    constexpr int base = static_cast<int>(ContextAction::ToggleColumnBase);
                    if (item.action >= base &&
                        item.action <= static_cast<int>(ContextAction::ToggleColumnLast)) {
                        item.checked = visible_cols_[static_cast<std::size_t>(item.action - base)];
                        item.check_anim.SetTarget(item.checked ? 1.0F : 0.0F);
                    } else {
                        context_menu_open_ = false;
                        open_menu_idx_.reset();
                    }
                    window_.RequestRedraw();
                    return;
                }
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
        auto to_ui = [](SkRect r) { return UiRect{r.left(), r.top(), r.width(), r.height()}; };
        if (table_scroll_.BeginScrollbarDrag(
                ScrollState::ScrollbarTrackRect(to_ui(table_body_rect_)), x, y) ||
            (sidebar_visible_ &&
             sidebar_scroll_.BeginScrollbarDrag(
                 ScrollState::ScrollbarTrackRect(to_ui(sidebar_rect_)), x, y)) ||
            (inspector_open_ &&
             inspector_scroll_.BeginScrollbarDrag(
                 ScrollState::ScrollbarTrackRect(to_ui(inspector_scroll_rect_)), x, y))) {
            window_.RequestRedraw();
            return;
        }

        if (search_rect_.contains(x, y)) {
            if (!search_input_.text.empty() && SearchInputClearRect(search_rect_).contains(x, y)) {
                search_input_.SetText("");
                table_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
            if (HandleTextInputMouseDown(search_input_, search_rect_, font_small_, x, y, true, true,
                                         shift)) {
                ResetCursorBlink();
                window_.RequestRedraw();
                return;
            }
            search_input_.Focus();
            ResetCursorBlink();
            window_.RequestRedraw();
            return;
        }
        search_input_.Blur();
        content_filter_input_.Blur();
        log_filter_input_.Blur();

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
                } else if (i == 9) {
                    OpenSearchWindow();
                } else if (i == 10) {
                    OpenRssWindow();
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
        if (status_update_btn_rect_.contains(x, y)) {
            std::optional<GitHubReleaseInfo> cached;
            {
                std::scoped_lock lock(startup_update_mutex_);
                cached = available_update_;
            }
            OpenUpdateWindow(std::move(cached));
            window_.RequestRedraw();
            return;
        }
    } else if (btn == MouseButton::Right) {
        if (status_dl_rect_.contains(x, y)) {
            OpenSpeedLimitMenu(x, y, false);
            window_.RequestRedraw();
            return;
        }
        if (status_ul_rect_.contains(x, y)) {
            OpenSpeedLimitMenu(x, y, true);
            window_.RequestRedraw();
            return;
        }
        if (status_alt_btn_rect_.contains(x, y)) {
            OpenSpeedLimitMenu(x, y, false);
            window_.RequestRedraw();
            return;
        }
    }

    if (btn == MouseButton::Left) {

        if (inspector_tab_strip_rect_.contains(x, y)) {
            static constexpr std::array<std::size_t, 7> kTabHitOrder{6U, 0U, 1U, 2U, 3U, 4U, 5U};
            for (const std::size_t i : kTabHitOrder) {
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
        if (post_dl_sm_.IsCountdownActive() && y < table_rect_.top() + TableTopOffset()) {
            if (btn == MouseButton::Left) {
                if (post_dl_cancel_btn_.contains(x, y)) {
                    post_dl_sm_.Cancel();
                    window_.RequestRedraw();
                } else if (post_dl_exec_btn_.contains(x, y)) {
                    const auto act = post_dl_sm_.ExecuteNow();
                    window_.RequestRedraw();
                    ExecutePostDownloadAction(act);
                }
            }
            return;
        }
        const float hdr_top = table_rect_.top() + TableTopOffset();
        if (y < hdr_top + kTableHeaderH) {
            if (btn == MouseButton::Right) {
                OpenHeaderColumnMenu(x, y);
                window_.RequestRedraw();
                return;
            }
            if (btn == MouseButton::Left) {
                const float local_x = x - (table_rect_.left() + 4.0F);
                if (auto div_col =
                        HitTestColumnDividerOrdered(local_x, col_widths_, column_order_)) {
                    resizing_col_ = *div_col;
                    resize_start_x_ = x;
                    resize_start_width_ = col_widths_[*div_col];
                    window_.SetCursorShape(CursorShape::SizeWE);
                    window_.RequestRedraw();
                    return;
                }
                if (auto col = HitTestColumnHeaderOrdered(local_x, col_widths_, column_order_)) {
                    dragging_col_ = *col;
                    col_drag_active_ = false;
                    col_drag_start_x_ = x;
                }
                window_.RequestRedraw();
                return;
            }
        }

        const float rel_y =
            y - (table_rect_.top() + TableTopOffset() + kTableHeaderH) + table_scroll_.offset_y;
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
                    selected_ids_.clear();
                    selected_ids_.insert(tid);
                    last_anchor_id_ = tid;
                }
            }
        } else if (!ctrl && !shift && btn == MouseButton::Left) {
            selected_ids_.clear();
        }
        window_.RequestRedraw();
        return;
    }

    if (btn == MouseButton::Right && sidebar_rect_.contains(x, y) && session_) {
        const float logical_w = static_cast<float>(backend_.Width()) / dpi;
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        for (const auto& item : sidebar_cat_rects_) {
            if (item.rect.contains(x, y) && item.name != "__all__" && item.name != "__uncat__") {
                context_sidebar_label_ = item.name;
                context_menu_items_ = {ContextMenuItem::Action(
                    "Remove Category '" + item.name + "'", 600, IconId::Trash, true)};
                context_menu_scroll_y_ = 0.0F;
                context_menu_kbd_idx_.reset();
                LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w,
                                  logical_h, font_body_, 190.0F, &context_menu_content_h_);
                context_menu_open_ = true;
                context_menu_reveal_.Snap(0.0F);
                context_menu_reveal_.SetTarget(1.0F);
                window_.RequestRedraw();
                return;
            }
        }
        for (const auto& item : sidebar_tag_rects_) {
            if (item.rect.contains(x, y) && item.name != "__all__" && item.name != "__untagged__") {
                context_sidebar_label_ = item.name;
                context_menu_items_ = {ContextMenuItem::Action("Remove Tag '" + item.name + "'",
                                                               601, IconId::Trash, true)};
                context_menu_scroll_y_ = 0.0F;
                context_menu_kbd_idx_.reset();
                LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w,
                                  logical_h, font_body_, 190.0F, &context_menu_content_h_);
                context_menu_open_ = true;
                context_menu_reveal_.Snap(0.0F);
                context_menu_reveal_.SetTarget(1.0F);
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Right && inspector_scroll_rect_.contains(x, y) &&
        inspector_tab_ == InspectorTab::Content) {
        const auto& tree_rows = content_tree_.VisibleRows();
        for (std::size_t i = 0; i < file_row_rects_.size() && i < tree_rows.size(); ++i) {
            if (file_row_rects_[i].contains(x, y)) {
                const float dpi = std::max(1.0F, window_.DpiScale());
                const float logical_w = static_cast<float>(backend_.Width()) / dpi;
                const float logical_h = static_cast<float>(backend_.Height()) / dpi;
                context_menu_items_.clear();
                if (!tree_rows[i].is_folder && tree_rows[i].file_index.has_value()) {
                    context_file_index_ = *tree_rows[i].file_index;
                    bool can_open_file = false;
                    if (const TorrentSnapshot* sel = PrimarySelectedTorrent(snap);
                        sel != nullptr && *context_file_index_ < sel->files.size() &&
                        !sel->save_path.empty()) {
                        const auto& f = sel->files[*context_file_index_];
                        std::error_code ec;
                        can_open_file =
                            (f.completed_bytes >= f.length) &&
                            std::filesystem::is_regular_file(
                                std::filesystem::path(sel->save_path) / f.relative_path, ec);
                    }
                    if (can_open_file) {
                        context_menu_items_.push_back(ContextMenuItem::Action(
                            "Open File", static_cast<int>(ContextAction::OpenContentFile),
                            IconId::FileText));
                    }
                    context_menu_items_.push_back(ContextMenuItem::Action(
                        "Open Containing Folder",
                        static_cast<int>(ContextAction::RevealContentFile), IconId::Folder));
                    context_menu_items_.push_back(ContextMenuItem::Separator());
                    context_menu_items_.push_back(
                        ContextMenuItem::Action("Rename File...", 410, IconId::FileText));
                    context_menu_items_.push_back(ContextMenuItem::Separator());
                }
                context_menu_items_.push_back(
                    ContextMenuItem::Action("Expand All", 411, IconId::ChevronDown));
                context_menu_items_.push_back(
                    ContextMenuItem::Action("Collapse All", 412, IconId::ChevronRight));
                context_menu_scroll_y_ = 0.0F;
                LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w,
                                  logical_h, font_body_, 190.0F, &context_menu_content_h_);
                context_menu_open_ = true;
                context_menu_reveal_.Snap(0.0F);
                context_menu_reveal_.SetTarget(1.0F);
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Right && inspector_scroll_rect_.contains(x, y) &&
        inspector_tab_ == InspectorTab::Trackers && snapshot_ &&
        PrimarySelectedTorrent(*snapshot_) != nullptr) {
        const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_);
        context_tracker_url_.clear();
        for (const auto& tr : tracker_row_rects_) {
            if (tr.rect.contains(x, y)) {
                context_tracker_url_ = tr.name;
                break;
            }
        }
        const float dpi = std::max(1.0F, window_.DpiScale());
        const float logical_w = static_cast<float>(backend_.Width()) / dpi;
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        context_menu_items_.clear();
        if (!context_tracker_url_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Copy Tracker URL", static_cast<int>(ContextAction::CopyTrackerUrl), IconId::Copy));
        }
        if (!sel->trackers.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Copy All Tracker URLs", static_cast<int>(ContextAction::CopyAllTrackerUrls),
                IconId::Copy));
        }
        if (!context_menu_items_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Separator());
        }
        context_menu_items_.push_back(ContextMenuItem::Action(
            "Force Reannounce", static_cast<int>(ContextAction::ForceReannounce),
            IconId::Activity));
        context_menu_items_.push_back(ContextMenuItem::Action(
            "Scrape Trackers", static_cast<int>(ContextAction::ForceScrape), IconId::Globe));
        context_menu_items_.push_back(ContextMenuItem::Separator());
        context_menu_items_.push_back(ContextMenuItem::Action(
            "Add / Edit Trackers...", static_cast<int>(ContextAction::EditTrackers),
            IconId::Settings));
        if (!context_tracker_url_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Remove Tracker", static_cast<int>(ContextAction::RemoveTracker), IconId::Trash,
                true));
        }
        context_menu_scroll_y_ = 0.0F;
        LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h,
                          font_body_, 210.0F, &context_menu_content_h_);
        context_menu_open_ = true;
        context_menu_reveal_.Snap(0.0F);
        context_menu_reveal_.SetTarget(1.0F);
        window_.RequestRedraw();
        return;
    }

    if (btn == MouseButton::Right && inspector_scroll_rect_.contains(x, y) &&
        inspector_tab_ == InspectorTab::HttpSources && snapshot_ &&
        PrimarySelectedTorrent(*snapshot_) != nullptr) {
        const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_);
        context_webseed_url_.clear();
        for (const auto& ws : webseed_row_rects_) {
            if (ws.rect.contains(x, y)) {
                context_webseed_url_ = ws.name;
                break;
            }
        }
        const float dpi = std::max(1.0F, window_.DpiScale());
        const float logical_w = static_cast<float>(backend_.Width()) / dpi;
        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
        context_menu_items_.clear();
        if (!context_webseed_url_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Copy URL", static_cast<int>(ContextAction::CopyWebSeedUrl), IconId::Copy));
        }
        if (!sel->web_seeds.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Copy All URLs", static_cast<int>(ContextAction::CopyAllWebSeedUrls),
                IconId::Copy));
        }
        if (!context_menu_items_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Separator());
        }
        context_menu_items_.push_back(ContextMenuItem::Action(
            "Add / Edit HTTP Sources...", static_cast<int>(ContextAction::EditWebSeeds),
            IconId::Settings));
        if (!context_webseed_url_.empty()) {
            context_menu_items_.push_back(ContextMenuItem::Action(
                "Remove HTTP Source", static_cast<int>(ContextAction::RemoveWebSeed), IconId::Trash,
                true));
        }
        context_menu_scroll_y_ = 0.0F;
        LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w, logical_h,
                          font_body_, 210.0F, &context_menu_content_h_);
        context_menu_open_ = true;
        context_menu_reveal_.Snap(0.0F);
        context_menu_reveal_.SetTarget(1.0F);
        window_.RequestRedraw();
        return;
    }

    if (btn == MouseButton::Right && inspector_scroll_rect_.contains(x, y) &&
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
                    ContextMenuItem::Action("Ban Peer (" + ip_only + ")", 400,
                                            IconId::AlertTriangle, true),
                    ContextMenuItem::Action("Copy Peer Address", 401, IconId::Copy)};
                LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, logical_w,
                                  logical_h, font_body_, 210.0F);
                context_menu_open_ = true;
                context_menu_reveal_.Snap(0.0F);
                context_menu_reveal_.SetTarget(1.0F);
                window_.RequestRedraw();
                return;
            }
        }
    }

    if (btn == MouseButton::Left && inspector_rect_.contains(x, y)) {
        if (inspector_tab_ == InspectorTab::Speed) {
            if (speed_global_btn_.contains(x, y)) {
                speed_show_global_ = true;
                window_.RequestRedraw();
                return;
            }
            if (speed_selected_btn_.contains(x, y) && snapshot_ &&
                PrimarySelectedTorrent(*snapshot_) != nullptr) {
                speed_show_global_ = false;
                window_.RequestRedraw();
                return;
            }
        }
        if (inspector_tab_ == InspectorTab::Log) {
            auto format_entries = [](std::span<const LogEntry* const> list) {
                auto lvl_str = [](LogLevel lvl) -> std::string_view {
                    switch (lvl) {
                    case LogLevel::Info:
                        return "INFO";
                    case LogLevel::Warning:
                        return "WARN";
                    case LogLevel::Error:
                        return "ERROR";
                    }
                    return "INFO";
                };
                auto cat_str = [](LogCategory c) -> std::string_view {
                    switch (c) {
                    case LogCategory::Session:
                        return "Session";
                    case LogCategory::Torrent:
                        return "Torrent";
                    case LogCategory::Tracker:
                        return "Tracker";
                    case LogCategory::Network:
                        return "Network";
                    case LogCategory::Automation:
                        return "Automation";
                    }
                    return "Session";
                };
                std::string out;
                for (const LogEntry* e : list) {
                    const std::time_t tt = static_cast<std::time_t>(e->timestamp_sec);
                    std::tm local_tm{};
                    localtime_s(&local_tm, &tt);
                    out += std::format("[{:02d}:{:02d}:{:02d}] [{}] [{}] {}\n", local_tm.tm_hour,
                                       local_tm.tm_min, local_tm.tm_sec, lvl_str(e->level),
                                       cat_str(e->category), e->message);
                }
                return out;
            };

            if (log_info_btn_.contains(x, y)) {
                log_show_info_ = !log_show_info_;
                inspector_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
            if (log_warn_btn_.contains(x, y)) {
                log_show_warn_ = !log_show_warn_;
                inspector_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
            if (log_error_btn_.contains(x, y)) {
                log_show_error_ = !log_show_error_;
                inspector_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
            if (log_filter_rect_.contains(x, y)) {
                search_input_.Blur();
                if (!log_filter_input_.text.empty() &&
                    SearchInputClearRect(log_filter_rect_).contains(x, y)) {
                    log_filter_input_.SetText("");
                    inspector_scroll_.offset_y = 0.0F;
                    window_.RequestRedraw();
                    return;
                }
                if (HandleTextInputMouseDown(log_filter_input_, log_filter_rect_, font_small_, x, y,
                                             true, true, shift)) {
                    ResetCursorBlink();
                    window_.RequestRedraw();
                    return;
                }
                log_filter_input_.Focus();
                ResetCursorBlink();
                window_.RequestRedraw();
                return;
            }
            log_filter_input_.Blur();
            if (log_clear_btn_.contains(x, y)) {
                if (session_) {
                    session_->ClearLog();
                }
                selected_log_seq_.reset();
                inspector_scroll_.offset_y = 0.0F;
                window_.RequestRedraw();
                return;
            }
            if (log_copy_btn_.contains(x, y)) {
                const auto entries = FilteredLogEntries();
                std::vector<const LogEntry*> to_copy;
                if (selected_log_seq_.has_value()) {
                    for (const LogEntry* e : entries) {
                        if (e->seq == *selected_log_seq_) {
                            to_copy.push_back(e);
                            break;
                        }
                    }
                }
                if (to_copy.empty()) {
                    to_copy = entries;
                }
                Win32Window::SetClipboardText(window_.Hwnd(), format_entries(to_copy));
                return;
            }
            if (log_save_btn_.contains(x, y)) {
                if (auto path = Win32Window::SaveFileDialog(
                        window_.Hwnd(), L"Save Execution Log", L"Log Files (*.log;*.txt)",
                        L"*.log;*.txt", L"log", L"harbour.log")) {
                    const auto entries = FilteredLogEntries();
                    const std::string text = format_entries(entries);
                    std::ofstream out(*path, std::ios::binary | std::ios::trunc);
                    if (out) {
                        out.write(text.data(), static_cast<std::streamsize>(text.size()));
                    }
                }
                return;
            }
            if (log_list_rect_.contains(x, y)) {
                constexpr float kRowH = 22.0F;
                const float rel_y = y - log_list_rect_.top() + inspector_scroll_.offset_y;
                const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
                const auto entries = FilteredLogEntries();
                if (idx < entries.size()) {
                    selected_log_seq_ = entries[idx]->seq;
                } else {
                    selected_log_seq_.reset();
                }
                window_.RequestRedraw();
                return;
            }
        }
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(snap); sel != nullptr) {
            if (inspector_tab_ == InspectorTab::Peers) {
                for (std::size_t c = 0U; c < inspector_col_rects_.size() && c < 7U; ++c) {
                    if (inspector_col_rects_[c].contains(x, y)) {
                        const auto col = static_cast<PeerSortColumn>(c);
                        if (peer_sort_col_ == col) {
                            peer_sort_asc_ = !peer_sort_asc_;
                        } else {
                            peer_sort_col_ = col;
                            peer_sort_asc_ =
                                (col != PeerSortColumn::DownSpeed &&
                                 col != PeerSortColumn::UpSpeed && col != PeerSortColumn::Progress);
                        }
                        inspector_scroll_.offset_y = 0.0F;
                        window_.RequestRedraw();
                        return;
                    }
                }
            }
            if (inspector_tab_ == InspectorTab::Trackers) {
                for (std::size_t c = 0U; c < inspector_col_rects_.size() && c < 4U; ++c) {
                    if (inspector_col_rects_[c].contains(x, y)) {
                        const auto col = static_cast<TrackerSortColumn>(c);
                        if (tracker_sort_col_ == col) {
                            tracker_sort_asc_ = !tracker_sort_asc_;
                        } else {
                            tracker_sort_col_ = col;
                            tracker_sort_asc_ = (col != TrackerSortColumn::Seeds &&
                                                 col != TrackerSortColumn::Completed);
                        }
                        inspector_scroll_.offset_y = 0.0F;
                        window_.RequestRedraw();
                        return;
                    }
                }
            }
            if (inspector_tab_ == InspectorTab::HttpSources) {
                for (std::size_t c = 0U; c < inspector_col_rects_.size() && c < 3U; ++c) {
                    if (inspector_col_rects_[c].contains(x, y)) {
                        const auto col = static_cast<WebSeedSortColumn>(c);
                        if (webseed_sort_col_ == col) {
                            webseed_sort_asc_ = !webseed_sort_asc_;
                        } else {
                            webseed_sort_col_ = col;
                            webseed_sort_asc_ = (col != WebSeedSortColumn::DownSpeed);
                        }
                        inspector_scroll_.offset_y = 0.0F;
                        window_.RequestRedraw();
                        return;
                    }
                }
            }
            if (inspector_tab_ == InspectorTab::Content && inspector_scroll_rect_.contains(x, y)) {
                if (!content_filter_input_.text.empty() &&
                    SearchInputClearRect(content_filter_rect_).contains(x, y)) {
                    content_filter_input_.SetText("");
                    content_filter_input_.Focus();
                    inspector_scroll_.offset_y = 0.0F;
                    ResetCursorBlink();
                    window_.RequestRedraw();
                    return;
                }
                if (HandleTextInputMouseDown(content_filter_input_, content_filter_rect_,
                                             font_small_, x, y, true, true, shift)) {
                    search_input_.Blur();
                    log_filter_input_.Blur();
                    ResetCursorBlink();
                    window_.RequestRedraw();
                    return;
                }
                if (content_all_btn_.contains(x, y) || content_none_btn_.contains(x, y)) {
                    const FilePriority next_p =
                        content_all_btn_.contains(x, y) ? FilePriority::Normal : FilePriority::Skip;
                    std::vector<FilePriority> updated;
                    updated.reserve(sel->files.size());
                    for (const auto& f : sel->files) {
                        updated.push_back(f.priority);
                    }
                    for (const std::size_t idx : content_tree_.MatchedFileIndices()) {
                        if (idx < updated.size()) {
                            updated[idx] = next_p;
                        }
                    }
                    session_->SetFilePriorities(sel->id, std::move(updated));
                    window_.RequestRedraw();
                    return;
                }
            }
            if (inspector_tab_ == InspectorTab::General &&
                inspector_seq_checkbox_rect_.contains(x, y)) {
                session_->SetSequential(sel->id, !sel->sequential);
                window_.RequestRedraw();
                return;
            }
            if (inspector_tab_ == InspectorTab::General &&
                inspector_first_last_rect_.contains(x, y)) {
                session_->SetFirstLastPiecePriority(sel->id, !sel->first_last_piece_priority);
                window_.RequestRedraw();
                return;
            }
            if (inspector_tab_ == InspectorTab::General &&
                inspector_super_seed_rect_.contains(x, y)) {
                session_->SetSuperSeeding(sel->id, !sel->super_seeding);
                window_.RequestRedraw();
                return;
            }
            if (inspector_tab_ == InspectorTab::Content && inspector_scroll_rect_.contains(x, y)) {
                const auto& tree_rows = content_tree_.VisibleRows();
                for (std::size_t i = 0; i < tree_rows.size(); ++i) {
                    const auto& row = tree_rows[i];
                    if (i < file_chevron_rects_.size() && file_chevron_rects_[i].contains(x, y)) {
                        content_tree_.ToggleExpand(row.node_id);
                        window_.RequestRedraw();
                        return;
                    }
                    std::vector<FilePriority> updated;
                    updated.reserve(sel->files.size());
                    for (const auto& f : sel->files) {
                        updated.push_back(f.priority);
                    }
                    if (i < file_checkbox_rects_.size() && file_checkbox_rects_[i].contains(x, y)) {
                        if (row.is_folder) {
                            const FilePriority next_p = (row.check_state == TriState::Checked)
                                                            ? FilePriority::Skip
                                                            : FilePriority::Normal;
                            for (const std::size_t fidx :
                                 content_tree_.DescendantFileIndices(row.node_id)) {
                                if (fidx < updated.size()) {
                                    updated[fidx] = next_p;
                                }
                            }
                            session_->SetFilePriorities(sel->id, std::move(updated));
                        } else if (row.file_index.has_value() && *row.file_index < updated.size()) {
                            updated[*row.file_index] =
                                updated[*row.file_index] == FilePriority::Skip
                                    ? FilePriority::Normal
                                    : FilePriority::Skip;
                            session_->SetFilePriorities(sel->id, std::move(updated));
                        }
                        window_.RequestRedraw();
                        return;
                    }
                    if (i < file_priority_rects_.size() && file_priority_rects_[i].contains(x, y)) {
                        const float logical_w = static_cast<float>(backend_.Width()) / dpi;
                        const float logical_h = static_cast<float>(backend_.Height()) / dpi;
                        std::size_t sel_idx = 1;
                        if (row.priority_summary == FolderPrioritySummary::Skip)
                            sel_idx = 0;
                        else if (row.priority_summary == FolderPrioritySummary::Normal)
                            sel_idx = 1;
                        else if (row.priority_summary == FolderPrioritySummary::High)
                            sel_idx = 2;
                        else if (row.priority_summary == FolderPrioritySummary::Low)
                            sel_idx = 3;
                        dropdown_file_torrent_id_ = sel->id;
                        dropdown_file_indices_ =
                            row.is_folder ? content_tree_.DescendantFileIndices(row.node_id)
                                          : (row.file_index.has_value()
                                                 ? std::vector<std::size_t>{*row.file_index}
                                                 : std::vector<std::size_t>{});
                        active_dropdown_.id = 2;
                        active_dropdown_.selected_index = sel_idx;
                        active_dropdown_.options = {"Skip", "Normal", "High", "Low"};
                        LayoutDropdownPopup(active_dropdown_,
                                            UiRect{file_priority_rects_[i].left(),
                                                   file_priority_rects_[i].top(),
                                                   file_priority_rects_[i].width(),
                                                   file_priority_rects_[i].height()},
                                            logical_w, logical_h, 24.0F, 84.0F);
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

    if (context_menu_open_) {
        if (context_menu_content_h_ > context_menu_rect_.height()) {
            const float max_s = context_menu_content_h_ - context_menu_rect_.height();
            context_menu_scroll_y_ =
                std::clamp(context_menu_scroll_y_ - delta_y * 36.0F, 0.0F, max_s);
            window_.RequestRedraw();
        }
        return;
    }
    if (active_dropdown_.open) {
        if (active_dropdown_.content_height > active_dropdown_.popup_rect.h) {
            active_dropdown_.ScrollBy(-delta_y * 36.0F);
            window_.RequestRedraw();
        }
        return;
    }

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
    if (down && hovered_tooltip_.has_value()) {
        hovered_tooltip_.reset();
        window_.CancelHoverTimer();
        tooltip_fade_.Snap(0.0F);
    }

    if (!down) {
        return;
    }
    auto get_clip = [this]() { return Win32Window::GetClipboardText(window_.Hwnd()); };
    auto set_clip = [this](std::string_view s) {
        Win32Window::SetClipboardText(window_.Hwnd(), s);
    };
    const TextInputKeyCallbacks clip_cb{get_clip, set_clip};

    if (vk == VK_ESCAPE) {
        context_menu_open_ = false;
        context_menu_kbd_idx_.reset();
        open_menu_idx_.reset();
        active_dropdown_.Close();
        dropdown_kbd_idx_.reset();
        if (content_filter_input_.focused && !content_filter_input_.text.empty()) {
            content_filter_input_.SetText("");
            inspector_scroll_.offset_y = 0.0F;
        } else {
            content_filter_input_.Blur();
        }
        if (log_filter_input_.focused && !log_filter_input_.text.empty()) {
            log_filter_input_.SetText("");
            inspector_scroll_.offset_y = 0.0F;
        } else {
            log_filter_input_.Blur();
        }
        if (search_input_.focused && !search_input_.text.empty()) {
            search_input_.SetText("");
            table_scroll_.offset_y = 0.0F;
        } else {
            search_input_.Blur();
        }
    } else if (context_menu_open_) {
        if (vk == VK_UP || vk == VK_DOWN) {
            std::vector<bool> selectable(context_menu_items_.size(), false);
            for (std::size_t i = 0U; i < context_menu_items_.size(); ++i) {
                selectable[i] =
                    !context_menu_items_[i].is_separator && context_menu_items_[i].enabled;
            }
            context_menu_kbd_idx_ =
                StepSelectableIndex(selectable, context_menu_kbd_idx_, (vk == VK_DOWN) ? 1 : -1);
            if (context_menu_kbd_idx_.has_value() &&
                context_menu_content_h_ > context_menu_rect_.height()) {
                const SkRect& ir = context_menu_items_[*context_menu_kbd_idx_].rect;
                const float rel_top = ir.top() - context_menu_rect_.top();
                const float rel_bot = ir.bottom() - context_menu_rect_.top();
                if (rel_top < context_menu_scroll_y_) {
                    context_menu_scroll_y_ = std::max(0.0F, rel_top - 4.0F);
                } else if (rel_bot > context_menu_scroll_y_ + context_menu_rect_.height()) {
                    context_menu_scroll_y_ =
                        std::min(context_menu_content_h_ - context_menu_rect_.height(),
                                 rel_bot - context_menu_rect_.height() + 4.0F);
                }
            }
        } else if ((vk == VK_RETURN || vk == VK_SPACE) && context_menu_kbd_idx_.has_value() &&
                   *context_menu_kbd_idx_ < context_menu_items_.size()) {
            auto& item = context_menu_items_[*context_menu_kbd_idx_];
            if (!item.is_separator && item.enabled) {
                ExecuteContextAction(item.action);
                constexpr int base = static_cast<int>(ContextAction::ToggleColumnBase);
                if (item.action >= base &&
                    item.action <= static_cast<int>(ContextAction::ToggleColumnLast)) {
                    item.checked = visible_cols_[static_cast<std::size_t>(item.action - base)];
                    item.check_anim.SetTarget(item.checked ? 1.0F : 0.0F);
                } else {
                    context_menu_open_ = false;
                    context_menu_kbd_idx_.reset();
                    open_menu_idx_.reset();
                }
            }
        }
        window_.RequestRedraw();
        return;
    } else if (active_dropdown_.open) {
        if (vk == VK_UP || vk == VK_DOWN) {
            std::vector<bool> selectable(active_dropdown_.options.size(), true);
            if (!dropdown_kbd_idx_.has_value()) {
                dropdown_kbd_idx_ = active_dropdown_.selected_index;
            }
            dropdown_kbd_idx_ =
                StepSelectableIndex(selectable, dropdown_kbd_idx_, (vk == VK_DOWN) ? 1 : -1);
            if (dropdown_kbd_idx_.has_value() &&
                active_dropdown_.content_height > active_dropdown_.popup_rect.h) {
                const float top =
                    static_cast<float>(*dropdown_kbd_idx_) * active_dropdown_.item_height;
                const float bot = top + active_dropdown_.item_height;
                if (top < active_dropdown_.scroll_y) {
                    active_dropdown_.ScrollBy(top - active_dropdown_.scroll_y);
                } else if (bot > active_dropdown_.scroll_y + active_dropdown_.popup_rect.h) {
                    active_dropdown_.ScrollBy(
                        bot - (active_dropdown_.scroll_y + active_dropdown_.popup_rect.h));
                }
            }
        } else if ((vk == VK_RETURN || vk == VK_SPACE) && dropdown_kbd_idx_.has_value() &&
                   *dropdown_kbd_idx_ < active_dropdown_.options.size()) {
            const std::size_t hit = *dropdown_kbd_idx_;
            if (active_dropdown_.id == 1) {
                filter_by_ = static_cast<SearchFilterBy>(hit);
                table_scroll_.offset_y = 0.0F;
            } else if (active_dropdown_.id == 2 && session_ && snapshot_ &&
                       dropdown_file_torrent_id_.has_value() && !dropdown_file_indices_.empty()) {
                const TorrentId tid = *dropdown_file_torrent_id_;
                for (const auto& t : snapshot_->torrents) {
                    if (t.id == tid) {
                        std::vector<FilePriority> updated;
                        updated.reserve(t.files.size());
                        for (const auto& f : t.files) {
                            updated.push_back(f.priority);
                        }
                        static constexpr std::array<FilePriority, 4> kPrios{
                            FilePriority::Skip, FilePriority::Normal, FilePriority::High,
                            FilePriority::Low};
                        const FilePriority np = kPrios[std::min<std::size_t>(hit, 3U)];
                        for (const std::size_t fidx : dropdown_file_indices_) {
                            if (fidx < updated.size()) {
                                updated[fidx] = np;
                            }
                        }
                        session_->SetFilePriorities(tid, std::move(updated));
                        break;
                    }
                }
            }
            active_dropdown_.Close();
            dropdown_kbd_idx_.reset();
        }
        window_.RequestRedraw();
        return;
    } else if (ctrl && vk == VK_OEM_COMMA) {
        OpenSettingsWindow();
    } else if (ctrl && vk == 'O') {
        if (auto p = Win32Window::OpenTorrentFileDialog(window_.Hwnd())) {
            OpenTorrentFromPath(*p);
        }
    } else if (ctrl && vk == 'F' && !search_rect_.isEmpty()) {
        search_input_.Focus(true);
        ResetCursorBlink();
    } else if (ctrl && vk == 'M') {
        OpenMagnetWindow();
    } else if (ctrl && vk == 'N') {
        OpenCreateTorrentWindow();
    } else if (ctrl && vk == 'K') {
        OpenSearchWindow();
    } else if (ctrl && vk == 'R') {
        OpenRssWindow();
    } else if (content_filter_input_.focused) {
        ResetCursorBlink();
        (void)HandleTextInputKey(content_filter_input_, vk, ctrl, shift, clip_cb);
        inspector_scroll_.offset_y = 0.0F;
    } else if (log_filter_input_.focused) {
        ResetCursorBlink();
        (void)HandleTextInputKey(log_filter_input_, vk, ctrl, shift, clip_cb);
    } else if (search_input_.focused &&
               !(vk == VK_DELETE && search_input_.text.empty() && !selected_ids_.empty())) {
        ResetCursorBlink();
        (void)HandleTextInputKey(search_input_, vk, ctrl, shift, clip_cb);
    } else if (vk == VK_F2 && !selected_ids_.empty() && snapshot_) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(*snapshot_); sel != nullptr) {
            OpenRenameWindow(sel->id, sel->name);
        }
    } else if (vk == VK_DELETE && !selected_ids_.empty()) {
        OpenRemoveWindow(shift);
    } else if (ctrl && vk == 'I') {
        OpenStatisticsWindow();
    } else if (ctrl && vk == 'A' && snapshot_) {
        const auto rows = FilteredAndSortedRows(*snapshot_);
        selected_ids_.clear();
        for (const auto* r : rows) {
            selected_ids_.insert(r->id);
        }
        if (!rows.empty()) {
            last_anchor_id_ = rows.front()->id;
        }
    } else if ((vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT || vk == VK_HOME ||
                vk == VK_END) &&
               snapshot_) {
        const auto rows = FilteredAndSortedRows(*snapshot_);
        if (!rows.empty()) {
            std::size_t anchor_idx = 0;
            bool has_anchor = false;
            if (last_anchor_id_.has_value()) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (rows[i]->id == *last_anchor_id_) {
                        anchor_idx = i;
                        has_anchor = true;
                        break;
                    }
                }
            }
            std::size_t cur_idx = anchor_idx;
            bool has_cur = has_anchor;
            if (focus_id_.has_value()) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (rows[i]->id == *focus_id_) {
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
                        anchor_idx = i;
                        has_cur = true;
                        has_anchor = true;
                        break;
                    }
                }
            }
            const std::size_t page_rows = std::max<std::size_t>(
                1U, static_cast<std::size_t>(table_body_rect_.height() / kTableRowH));
            std::size_t next_idx = cur_idx;
            if (vk == VK_HOME) {
                next_idx = 0U;
            } else if (vk == VK_END) {
                next_idx = rows.size() - 1U;
            } else if (!has_cur) {
                next_idx = (vk == VK_UP || vk == VK_PRIOR) ? (rows.size() - 1U) : 0U;
            } else if (vk == VK_UP && cur_idx > 0U) {
                next_idx = cur_idx - 1U;
            } else if (vk == VK_DOWN && cur_idx + 1U < rows.size()) {
                next_idx = cur_idx + 1U;
            } else if (vk == VK_PRIOR) {
                next_idx = cur_idx > page_rows ? (cur_idx - page_rows) : 0U;
            } else if (vk == VK_NEXT) {
                next_idx = std::min(rows.size() - 1U, cur_idx + page_rows);
            }
            if (shift && has_anchor) {
                const auto [lo, hi] = ComputeAnchorSelectionRange(anchor_idx, next_idx);
                selected_ids_.clear();
                for (std::size_t i = lo; i <= hi; ++i) {
                    selected_ids_.insert(rows[i]->id);
                }
            } else {
                selected_ids_.clear();
                selected_ids_.insert(rows[next_idx]->id);
                last_anchor_id_ = rows[next_idx]->id;
            }
            focus_id_ = rows[next_idx]->id;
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
            ShellExecuteW(window_.Hwnd(), L"open", ToWide(sel->save_path).c_str(), nullptr, nullptr,
                          SW_SHOWNORMAL);
        }
    }
    window_.RequestRedraw();
}

bool HarbourApp::OnMouseDoubleClick(MouseButton btn, float phys_x, float phys_y) {
    if (btn != MouseButton::Left || context_menu_open_ || open_menu_idx_.has_value() ||
        active_dropdown_.open) {
        return false;
    }
    const float dpi = std::max(1.0F, window_.DpiScale());
    const float x = phys_x / dpi;
    const float y = phys_y / dpi;
    const SessionSnapshot empty_snap;
    const SessionSnapshot& snap = snapshot_ ? *snapshot_ : empty_snap;

    if (table_rect_.contains(x, y)) {
        const float hdr_top = table_rect_.top() + TableTopOffset();
        if (y >= hdr_top && y < hdr_top + kTableHeaderH) {
            const float local_x = x - (table_rect_.left() + 4.0F);
            if (auto div_col = HitTestColumnDividerOrdered(local_x, col_widths_, column_order_)) {
                AutoFitColumnWidth(*div_col, snap);
                window_.RequestRedraw();
                return true;
            }
            return false;
        }
        const SkRect body_rect = SkRect::MakeLTRB(table_rect_.left(), hdr_top + kTableHeaderH,
                                                  table_rect_.right(), table_rect_.bottom());
        const auto sb_track = ScrollState::ScrollbarTrackRect(
            UiRect{body_rect.left(), body_rect.top(), body_rect.width(), body_rect.height()});
        if (table_scroll_.MaxScroll() > 0.0F && sb_track.Contains(x, y)) {
            return true;
        }
        const auto rows = FilteredAndSortedRows(snap);
        const float rel_y = y - (hdr_top + kTableHeaderH) + table_scroll_.offset_y;
        const auto row_idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kTableRowH);
        if (y >= hdr_top + kTableHeaderH && row_idx < rows.size()) {
            RevealTorrentInExplorer(*rows[row_idx]);
            return true;
        }
        return false;
    }

    if (inspector_open_ && inspector_scroll_rect_.contains(x, y) &&
        inspector_tab_ == InspectorTab::Content) {
        if (const TorrentSnapshot* sel = PrimarySelectedTorrent(snap); sel != nullptr) {
            const auto& tree_rows = content_tree_.VisibleRows();
            for (std::size_t i = 0U; i < tree_rows.size() && i < file_row_rects_.size(); ++i) {
                if ((i < file_chevron_rects_.size() && file_chevron_rects_[i].contains(x, y)) ||
                    (i < file_checkbox_rects_.size() && file_checkbox_rects_[i].contains(x, y)) ||
                    (i < file_priority_rects_.size() && file_priority_rects_[i].contains(x, y))) {
                    continue;
                }
                if (file_row_rects_[i].contains(x, y)) {
                    if (tree_rows[i].is_folder) {
                        content_tree_.ToggleExpand(tree_rows[i].node_id);
                        window_.RequestRedraw();
                        return true;
                    }
                    if (tree_rows[i].file_index.has_value()) {
                        OpenContentFile(*sel, *tree_rows[i].file_index, false);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

void HarbourApp::OnChar(std::uint32_t codepoint) {
    if (content_filter_input_.focused) {
        content_filter_input_.InsertChar(codepoint);
        inspector_scroll_.offset_y = 0.0F;
        ResetCursorBlink();
        window_.RequestRedraw();
    } else if (log_filter_input_.focused) {
        log_filter_input_.InsertChar(codepoint);
        ResetCursorBlink();
        window_.RequestRedraw();
    } else if (search_input_.focused) {
        search_input_.InsertChar(codepoint);
        ResetCursorBlink();
        window_.RequestRedraw();
    }
}

void HarbourApp::OnDropFiles(std::vector<std::filesystem::path> paths) {
    window_.ShowAndRestore();
    const auto classified = ClassifyDroppedPaths(paths);
    if (!classified.torrent_files.empty()) {
        for (const auto& p : classified.torrent_files) {
            pending_torrent_drops_.push_back(p);
        }
        if (!add_dialog_.IsOpen()) {
            OpenNextQueuedTorrentDrop();
        }
    } else if (classified.create_source.has_value()) {
        OpenCreateTorrentWindow(*classified.create_source);
    }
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
    } else if (command_id == kTrayCmdToggleAltSpeed && snapshot_) {
        session_->SetAltSpeedEnabled(!snapshot_->alt_speed_active);
    } else if (command_id == kTrayCmdExit) {
        allow_background_quit_ = true;
        window_.RequestQuit();
    }
}

} // namespace harbour
