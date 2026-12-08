#include "ui/app.hpp"
#include "ui/app_helpers.hpp"

#include "ui/layout/table_model.hpp"
#include "ui/widgets/piece_heatmap.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkFontMetrics.h"
#include "include/core/SkRRect.h"

#include <algorithm>
#include <array>

namespace harbour {
using namespace ui_detail;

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
        DrawSplitHandle(canvas, split_rect_,
                        split_.dragging || split_rect_.contains(mouse_x_, mouse_y_), palette_);
        DrawInspector(canvas, inspector_rect_, PrimarySelectedTorrent(snap));
    }
    DrawInspectorTabStrip(canvas, inspector_tab_strip_rect_);

    DrawStatusBar(canvas, statusbar_rect_, snap);

    if (context_menu_open_) {
        context_menu_reveal_.SetTarget(1.0F);
        harbour::DrawContextMenu(canvas, context_menu_rect_, context_menu_items_, mouse_x_,
                                 mouse_y_, font_body_, palette_, context_menu_reveal_.current);
        tooltip_fade_.Snap(0.0F);
    } else if (active_dropdown_.open) {
        DrawDropdownPopup(canvas, active_dropdown_, mouse_x_, mouse_y_, font_small_, palette_);
        tooltip_fade_.Snap(0.0F);
    } else if (hovered_tooltip_.has_value() &&
               (now - tooltip_hover_since_) >= std::chrono::milliseconds(400)) {
        tooltip_fade_.SetTarget(1.0F);
        DrawTooltip(canvas, ToSkRect(hovered_tooltip_->rect), logical_w, logical_h,
                    hovered_tooltip_->text, font_small_, palette_, tooltip_fade_.current);
    } else {
        tooltip_fade_.Snap(0.0F);
    }

    canvas->restore();
    backend_.EndFrame();
    const bool keep_animating = anim_active || seq_checkbox_anim_.IsActive() ||
                                first_last_anim_.IsActive() || super_seed_anim_.IsActive() ||
                                std::any_of(file_check_anims_.begin(), file_check_anims_.end(),
                                            [](const auto& a) { return a.IsActive(); });
    window_.SetAnimationActive(keep_animating);
}

void HarbourApp::DrawMenuBar(SkCanvas* canvas, SkRect area) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(area.left(), area.bottom() - 0.5F, area.right(), area.bottom() - 0.5F, sep);

    static constexpr std::array<std::string_view, 5> kMenuLabels{"File", "Edit", "View", "Tools",
                                                                 "Help"};
    float x = area.left() + 4.0F;
    for (std::size_t i = 0; i < kMenuLabels.size(); ++i) {
        const float tw = font_body_.measureText(kMenuLabels[i].data(), kMenuLabels[i].size(),
                                                SkTextEncoding::kUTF8);
        const float w = std::ceil(tw) + 16.0F;
        menu_item_rects_[i] = SkRect::MakeXYWH(x, area.top() + 1.0F, w, area.height() - 2.0F);
        const bool active =
            (context_menu_open_ && open_menu_idx_.has_value() && *open_menu_idx_ == i);
        const bool hovered = menu_item_rects_[i].contains(mouse_x_, mouse_y_);
        if (active || hovered) {
            SkPaint hl;
            hl.setColor(ToSkColor(active ? palette_.bg_selected : palette_.bg_elevated));
            canvas->drawRect(menu_item_rects_[i], hl);
        }
        DrawTextBox(canvas, kMenuLabels[i], font_body_,
                    active ? palette_.text_on_accent : palette_.text_primary, menu_item_rects_[i],
                    TextAlign::Center, false);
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
        DrawIconButton(canvas, btn.rect, btn.icon, palette_, is_hovered, false, btn.enabled,
                       btn.primary, toolbar_hover_anim_[i].current, btn.icon_color);
        AddTooltipZone(btn.rect, btn.tooltip);
        x += kBtnSize + 4.0F;
    }

    constexpr float kCtrlH = 28.0F;
    const float ctrl_y = area.top() + (area.height() - kCtrlH) * 0.5F;
    constexpr float kFilterByBtnW = 92.0F;
    constexpr float kFilterByLabelW = 58.0F;
    constexpr float kSearchW = 220.0F;
    const float right_edge = area.right() - 8.0F;
    filter_by_btn_rect_ =
        SkRect::MakeXYWH(right_edge - kFilterByBtnW, ctrl_y, kFilterByBtnW, kCtrlH);
    const SkRect filter_lbl_rect = SkRect::MakeXYWH(
        filter_by_btn_rect_.left() - kFilterByLabelW - 4.0F, ctrl_y, kFilterByLabelW, kCtrlH);
    search_rect_ =
        SkRect::MakeXYWH(filter_lbl_rect.left() - kSearchW - 8.0F, ctrl_y, kSearchW, kCtrlH);

    if (search_rect_.left() > x + 16.0F) {
        DrawSearchInput(canvas, search_rect_, search_input_, font_small_, palette_, cursor_visible_,
                        true);
        AddTooltipZone(search_rect_, "Filter visible torrents (Ctrl+F)");
        DrawTextBox(canvas, "Filter by", font_small_, palette_.text_secondary, filter_lbl_rect,
                    TextAlign::Right, false);
        std::string_view by_label = "Name";
        if (filter_by_ == SearchFilterBy::Category)
            by_label = "Category";
        else if (filter_by_ == SearchFilterBy::Tracker)
            by_label = "Tracker";
        else if (filter_by_ == SearchFilterBy::SavePath)
            by_label = "Save Path";
        DrawDropdownTrigger(canvas, filter_by_btn_rect_, by_label, font_small_, palette_,
                            filter_by_btn_rect_.contains(mouse_x_, mouse_y_),
                            active_dropdown_.open && active_dropdown_.id == 1, true);
        AddTooltipZone(filter_by_btn_rect_, "Choose which field the search box filters");
    } else {
        search_rect_ = SkRect::MakeEmpty();
        filter_by_btn_rect_ = SkRect::MakeEmpty();
    }
}

void HarbourApp::DrawSidebar(SkCanvas* canvas, SkRect area,
                             const std::vector<TorrentSnapshot>& all) {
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
        if (t.state == TorrentState::Downloading || t.state == TorrentState::FetchingMetadata)
            ++counts[1];
        if (t.state == TorrentState::Seeding)
            ++counts[2];
        if (t.progress >= 0.9999 && t.wanted_bytes > 0)
            ++counts[3];
        if (t.state != TorrentState::Paused && t.state != TorrentState::Error)
            ++counts[4];
        if (t.state == TorrentState::Paused)
            ++counts[5];
        if (t.download_bps > 1.0 || t.upload_bps > 1.0)
            ++counts[6];
        else
            ++counts[7];
        if (IsTorrentStalled(t))
            ++counts[8];
        if (t.state == TorrentState::Checking)
            ++counts[9];
        if (t.state == TorrentState::Error)
            ++counts[10];

        if (t.category.empty())
            ++uncat_count;
        if (t.tags.empty())
            ++untagged_count;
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
                if (!host.empty())
                    hosts.insert(host);
            }
            if (has_err)
                ++tracker_err_count;
            for (const auto& h : hosts) {
                ++tracker_host_counts[h];
            }
        }
    }

    static constexpr std::array<std::string_view, 11> kNames{
        "All",    "Downloading", "Seeding", "Completed", "Resumed", "Paused",
        "Active", "Inactive",    "Stalled", "Checking",  "Errored"};
    static constexpr std::array<IconId, 11> kIcons{
        IconId::Layers, IconId::ArrowDown, IconId::ArrowUp,      IconId::CheckCircle,
        IconId::Play,   IconId::Pause,     IconId::ArrowUpDown,  IconId::ArrowUpDown,
        IconId::Clock,  IconId::Refresh,   IconId::AlertTriangle};
    const std::array<ColorRgba, 11> kIconCols{
        palette_.icon_blue,  palette_.icon_green,  palette_.icon_blue, palette_.icon_purple,
        palette_.icon_green, palette_.icon_orange, palette_.icon_teal, palette_.icon_red,
        palette_.icon_teal,  palette_.icon_green,  palette_.icon_red};

    const SessionSettings cur_cfg = session_ ? session_->CurrentSettings() : SessionSettings{};
    constexpr float kRowH = 22.0F;
    constexpr float kHdrH = 22.0F;

    float est_h = 8.0F + kHdrH * 4.0F;
    if (sec_status_open_)
        est_h += static_cast<float>(kNames.size()) * kRowH;
    if (sec_cats_open_)
        est_h += static_cast<float>(2U + cur_cfg.categories.size()) * kRowH;
    if (sec_tags_open_)
        est_h += static_cast<float>(2U + cur_cfg.tags.size()) * kRowH;
    if (sec_trackers_open_)
        est_h += static_cast<float>(3U + tracker_host_counts.size()) * kRowH;
    sidebar_scroll_.SetBounds(est_h, frame.height());

    canvas->save();
    canvas->clipRect(frame);

    sidebar_item_rects_.clear();
    sidebar_cat_rects_.clear();
    sidebar_tag_rects_.clear();
    sidebar_tracker_rects_.clear();

    float y = frame.top() + 4.0F - sidebar_scroll_.offset_y;

    auto draw_section_hdr = [&](std::string_view title, bool is_open, SkRect& out_hdr,
                                bool with_plus, SkRect* out_plus) {
        out_hdr = SkRect::MakeXYWH(frame.left(), y,
                                   with_plus ? (frame.width() - 24.0F) : frame.width(), kHdrH);
        DrawIcon(canvas, is_open ? IconId::ChevronDown : IconId::ChevronRight,
                 SkRect::MakeXYWH(frame.left() + 6.0F, y + 5.0F, 12.0F, 12.0F),
                 palette_.text_secondary, 1.5F);
        DrawTextBox(canvas, title, font_header_, palette_.text_primary,
                    SkRect::MakeLTRB(frame.left() + 20.0F, y, out_hdr.right(), y + kHdrH),
                    TextAlign::Left, false);
        if (with_plus && out_plus != nullptr) {
            *out_plus = SkRect::MakeXYWH(frame.right() - 22.0F, y + 2.0F, 18.0F, 18.0F);
            DrawIcon(
                canvas, IconId::Plus,
                SkRect::MakeXYWH(out_plus->left() + 2.0F, out_plus->top() + 2.0F, 14.0F, 14.0F),
                out_plus->contains(mouse_x_, mouse_y_) ? palette_.accent_primary
                                                       : palette_.text_secondary,
                1.5F);
            AddTooltipZone(*out_plus,
                           out_plus == &sidebar_add_cat_btn_ ? "Add Category" : "Add Tag");
        }
        y += kHdrH;
    };

    auto draw_tree_row = [&](std::string_view label, std::size_t count, IconId ic, ColorRgba ic_col,
                             bool selected, SkRect& out_rect) {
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
        DrawIcon(canvas, ic, SkRect::MakeXYWH(frame.left() + 12.0F, y + 4.0F, 14.0F, 14.0F),
                 selected ? palette_.text_on_accent : ic_col, 1.5F);
        const std::string text = std::format("{} ({})", label, count);
        const SkRect text_r =
            SkRect::MakeLTRB(frame.left() + 30.0F, y, frame.right() - 6.0F, y + kRowH);
        DrawTextBox(canvas, text, font_small_,
                    selected ? palette_.text_on_accent : palette_.text_primary, text_r,
                    TextAlign::Left, true);
        if (font_small_.measureText(text.data(), text.size(), SkTextEncoding::kUTF8) >
            text_r.width()) {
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
        draw_tree_row("All", all.size(), IconId::Layers, palette_.icon_blue,
                      active_filter_ == SidebarFilter::Category && active_category_.empty(), all_r);
        sidebar_cat_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect uncat_r{};
        draw_tree_row("Uncategorized", uncat_count, IconId::FileText, palette_.icon_blue,
                      active_filter_ == SidebarFilter::Uncategorized, uncat_r);
        sidebar_cat_rects_.push_back(SidebarLabelItem{"__uncat__", uncat_r});

        for (const auto& cat : cur_cfg.categories) {
            std::size_t cnt = 0;
            for (const auto& t : all) {
                if (t.category == cat.name)
                    ++cnt;
            }
            SkRect r{};
            draw_tree_row(cat.name, cnt, IconId::Folder, palette_.icon_blue,
                          active_filter_ == SidebarFilter::Category && active_category_ == cat.name,
                          r);
            sidebar_cat_rects_.push_back(SidebarLabelItem{cat.name, r});
        }
    }

    y += 4.0F;
    draw_section_hdr("Tags", sec_tags_open_, sec_tags_hdr_, true, &sidebar_add_tag_btn_);
    if (sec_tags_open_) {
        SkRect all_r{};
        draw_tree_row("All", all.size(), IconId::Layers, palette_.icon_blue,
                      active_filter_ == SidebarFilter::Tag && active_tag_.empty(), all_r);
        sidebar_tag_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect untag_r{};
        draw_tree_row("Untagged", untagged_count, IconId::Tag, palette_.icon_blue,
                      active_filter_ == SidebarFilter::Untagged, untag_r);
        sidebar_tag_rects_.push_back(SidebarLabelItem{"__untagged__", untag_r});

        for (const auto& tag : cur_cfg.tags) {
            std::size_t cnt = 0;
            for (const auto& t : all) {
                if (std::ranges::find(t.tags, tag) != t.tags.end())
                    ++cnt;
            }
            SkRect r{};
            draw_tree_row(tag, cnt, IconId::Tag, palette_.icon_teal,
                          active_filter_ == SidebarFilter::Tag && active_tag_ == tag, r);
            sidebar_tag_rects_.push_back(SidebarLabelItem{tag, r});
        }
    }

    y += 4.0F;
    draw_section_hdr("Trackers", sec_trackers_open_, sec_trackers_hdr_, false, nullptr);
    if (sec_trackers_open_) {
        SkRect all_r{};
        draw_tree_row("All", all.size(), IconId::Globe, palette_.icon_blue,
                      active_filter_ == SidebarFilter::TrackerHost && active_tracker_.empty(),
                      all_r);
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__all__", all_r});

        SkRect tless_r{};
        draw_tree_row("Trackerless", trackerless_count, IconId::Globe, palette_.text_muted,
                      active_filter_ == SidebarFilter::Trackerless, tless_r);
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__trackerless__", tless_r});

        SkRect err_r{};
        draw_tree_row("Error", tracker_err_count, IconId::AlertTriangle, palette_.icon_red,
                      active_filter_ == SidebarFilter::TrackerError, err_r);
        sidebar_tracker_rects_.push_back(SidebarLabelItem{"__error__", err_r});

        for (const auto& [host, cnt] : tracker_host_counts) {
            SkRect r{};
            draw_tree_row(host, cnt, IconId::Globe, palette_.icon_blue,
                          active_filter_ == SidebarFilter::TrackerHost && active_tracker_ == host,
                          r);
            sidebar_tracker_rects_.push_back(SidebarLabelItem{host, r});
        }
    }

    canvas->restore();
}

void HarbourApp::DrawTorrentTable(SkCanvas* canvas, SkRect area,
                                  std::vector<const TorrentSnapshot*> rows) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_canvas));
    canvas->drawRect(area, bg);

    const SkRect header_rect =
        SkRect::MakeXYWH(area.left(), area.top(), area.width(), kTableHeaderH);
    SkPaint hdr_bg;
    hdr_bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(header_rect, hdr_bg);

    static constexpr std::array<std::string_view, kTableColumnCount> kCols{
        "#",     "Name",       "Size",     "Progress", "Status", "Seeds",
        "Peers", "Down Speed", "Up Speed", "ETA",      "Ratio",  "Category"};
    const auto fitted = ComputeTableColumnWidths(std::max(0.0F, area.width() - 8.0F),
                                                 custom_col_widths_, visible_cols_);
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
        const ColorRgba label_color = is_sorted ? palette_.text_primary : palette_.text_secondary;
        if (is_sorted && cell_w >= 28.0F) {
            constexpr float kIconSize = 11.0F;
            constexpr float kIconGap = 4.0F;
            const float label_w =
                font_header_.measureText(kCols[c].data(), kCols[c].size(), SkTextEncoding::kUTF8);
            const float icon_x =
                std::min(cell.right() - kIconSize, cell.left() + label_w + kIconGap);
            const SkRect text_rect =
                SkRect::MakeXYWH(cell.left(), header_rect.top(),
                                 std::max(0.0F, cell_w - kIconGap - kIconSize), kTableHeaderH);
            DrawTextBox(canvas, kCols[c], font_header_, label_color, text_rect, TextAlign::Left,
                        true);
            const SkRect icon_box =
                SkRect::MakeXYWH(icon_x, chevron_center_y - kIconSize * 0.5F, kIconSize, kIconSize);
            DrawIcon(canvas, sort_ascending_ ? IconId::ChevronUp : IconId::ChevronDown, icon_box,
                     palette_.accent_primary, 1.5F);
        } else {
            DrawTextBox(canvas, kCols[c], font_header_, label_color, cell, TextAlign::Left, true);
        }
        AddTooltipZone(SkRect::MakeXYWH(cx, header_rect.top(), col_widths_[c], kTableHeaderH),
                       std::string(kCols[c]) +
                           " â€” Click to sort; right-click to configure columns");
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
        DrawTextBox(canvas, "No torrents in this view", font_title_, palette_.text_primary,
                    SkRect::MakeXYWH(body_rect.left() + 24.0F, mid_y - 26.0F,
                                     body_rect.width() - 48.0F, 22.0F),
                    TextAlign::Center, true);
        constexpr std::string_view kPre = "Drop a .torrent file, or press ";
        constexpr std::string_view kMid = " / ";
        const float pre_w =
            font_small_.measureText(kPre.data(), kPre.size(), SkTextEncoding::kUTF8);
        const float mid_w =
            font_small_.measureText(kMid.data(), kMid.size(), SkTextEncoding::kUTF8);
        const float k1_w =
            std::max(22.0F, font_small_.measureText("Ctrl+O", 6, SkTextEncoding::kUTF8) + 12.0F);
        const float k2_w =
            std::max(22.0F, font_small_.measureText("Ctrl+M", 6, SkTextEncoding::kUTF8) + 12.0F);
        const float total_sub_w = pre_w + k1_w + mid_w + k2_w;
        float sx = body_rect.centerX() - total_sub_w * 0.5F;
        const float sub_y = mid_y + 4.0F;
        DrawTextBox(canvas, kPre, font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sx, sub_y, pre_w, 22.0F));
        sx += pre_w;
        sx += DrawKeycap(canvas, sx, sub_y + 1.0F, "Ctrl+O", font_small_, palette_);
        DrawTextBox(canvas, kMid, font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sx, sub_y, mid_w, 22.0F));
        sx += mid_w;
        (void)DrawKeycap(canvas, sx, sub_y + 1.0F, "Ctrl+M", font_small_, palette_);
    } else {
        const auto vis =
            ComputeVisibleRows(rows.size(), kTableRowH, table_scroll_.offset_y, body_rect.height());

        canvas->save();
        canvas->clipRect(body_rect);
        for (std::size_t idx = vis.first; idx < vis.last_exclusive; ++idx) {
            const TorrentSnapshot* t = rows[idx];
            const float ry =
                body_rect.top() + static_cast<float>(idx) * kTableRowH - table_scroll_.offset_y;
            const SkRect row_rect =
                SkRect::MakeXYWH(body_rect.left(), ry, body_rect.width(), kTableRowH);
            const bool is_selected = selected_ids_.contains(t->id);
            const bool is_hovered = row_rect.contains(mouse_x_, mouse_y_);

            if (is_selected || is_hovered) {
                SkPaint rbg;
                rbg.setColor(ToSkColor(is_selected ? palette_.bg_selected : palette_.bg_elevated));
                canvas->drawRect(row_rect, rbg);
            }

            const ColorRgba accent = StateAccentColor(t->state, palette_);
            const ColorRgba primary_fg =
                is_selected ? palette_.text_on_accent : palette_.text_primary;
            const ColorRgba secondary_fg =
                is_selected ? palette_.text_on_accent : palette_.text_secondary;
            const ColorRgba status_fg = is_selected ? palette_.text_on_accent : accent;
            const ColorRgba muted_fg = is_selected ? palette_.text_on_accent : palette_.text_muted;

            float x = area.left() + 4.0F;
            auto cell_at = [&](std::size_t c) {
                if (col_widths_[c] <= 0.0F) {
                    return SkRect::MakeEmpty();
                }
                const SkRect r = SkRect::MakeXYWH(
                    x + 4.0F, ry, std::max(0.0F, col_widths_[c] - 8.0F), kTableRowH);
                x += col_widths_[c];
                return r;
            };

            const std::string q_str =
                t->queue_position > 0U ? std::to_string(t->queue_position) : "*";
            DrawTextBox(canvas, q_str, font_body_, muted_fg, cell_at(0), TextAlign::Left, true);

            const SkRect name_cell = cell_at(1);
            DrawTextBox(canvas, t->name, font_body_, primary_fg, name_cell, TextAlign::Left, true);
            if (name_cell.width() > 0.0F &&
                font_body_.measureText(t->name.data(), t->name.size(), SkTextEncoding::kUTF8) >
                    name_cell.width()) {
                AddTooltipZone(name_cell, t->name);
            }

            DrawTextBox(canvas, FormatBytes(t->wanted_bytes > 0 ? t->wanted_bytes : t->total_bytes),
                        font_body_, secondary_fg, cell_at(2), TextAlign::Left, true);
            DrawProgressBar(canvas, cell_at(3), t->progress, accent, font_small_, palette_, true);
            DrawTextBox(canvas, TorrentStateText(t->state), font_body_, status_fg, cell_at(4),
                        TextAlign::Left, true);
            DrawTextBox(canvas, std::to_string(t->connected_seeds), font_body_, secondary_fg,
                        cell_at(5), TextAlign::Left, true);
            DrawTextBox(canvas, std::to_string(t->connected_peers), font_body_, secondary_fg,
                        cell_at(6), TextAlign::Left, true);
            DrawTextBox(canvas,
                        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->download_bps))),
                        font_body_, primary_fg, cell_at(7), TextAlign::Left, true);
            DrawTextBox(canvas,
                        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, t->upload_bps))),
                        font_body_, secondary_fg, cell_at(8), TextAlign::Left, true);
            const std::uint64_t eta =
                t->eta_seconds > 0 ? static_cast<std::uint64_t>(t->eta_seconds) : 0ULL;
            DrawTextBox(canvas, FormatEta(eta), font_body_, secondary_fg, cell_at(9),
                        TextAlign::Left, true);

            const double ratio = t->verified_bytes > 0 ? static_cast<double>(t->uploaded_bytes) /
                                                             static_cast<double>(t->verified_bytes)
                                                       : 0.0;
            char ratio_buf[24]{};
            std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f", ratio);
            DrawTextBox(canvas, ratio_buf, font_body_, secondary_fg, cell_at(10), TextAlign::Left,
                        true);
            DrawTextBox(canvas,
                        t->category.empty() ? std::string_view("") : std::string_view(t->category),
                        font_body_, secondary_fg, cell_at(11), TextAlign::Left, true);
        }

        if (table_scroll_.MaxScroll() > 0.0F) {
            const UiRect track{body_rect.right() - 8.0F, body_rect.top() + 2.0F, 6.0F,
                               body_rect.height() - 4.0F};
            const UiRect thumb = table_scroll_.ScrollbarThumbRect(track);
            SkPaint tp;
            tp.setColor(ToSkColor(palette_.text_muted));
            canvas->drawRect(ToSkRect(thumb), tp);
        }
        canvas->restore();
    }
}

void HarbourApp::DrawInspector(SkCanvas* canvas, SkRect area, const TorrentSnapshot* selected) {
    SkPaint bg;
    bg.setColor(ToSkColor(palette_.bg_surface));
    canvas->drawRect(area, bg);

    SkPaint frame;
    frame.setStyle(SkPaint::kStroke_Style);
    frame.setStrokeWidth(1.0F);
    frame.setColor(ToSkColor(palette_.border_strong));
    canvas->drawRect(area.makeInset(0.5F, 0.5F), frame);

    const SkRect body = SkRect::MakeLTRB(area.left() + 10.0F, area.top() + 8.0F,
                                         area.right() - 10.0F, area.bottom() - 8.0F);
    if (body.height() <= 16.0F) {
        return;
    }

    if (selected == nullptr) {
        const float mid_y = body.centerY();
        DrawTextBox(canvas, "No torrent selected", font_body_, palette_.text_secondary,
                    SkRect::MakeXYWH(body.left(), mid_y - 18.0F, body.width(), 18.0F),
                    TextAlign::Center, true);
        DrawTextBox(
            canvas,
            "Select a row above to inspect transfer details, trackers, peers, content, and speed",
            font_small_, palette_.text_muted,
            SkRect::MakeXYWH(body.left(), mid_y + 2.0F, body.width(), 18.0F), TextAlign::Center,
            true);
        return;
    }

    file_checkbox_rects_.clear();
    file_priority_rects_.clear();
    file_row_rects_.clear();
    inspector_seq_checkbox_rect_ = SkRect::MakeEmpty();
    inspector_first_last_rect_ = SkRect::MakeEmpty();
    inspector_super_seed_rect_ = SkRect::MakeEmpty();

    if (inspector_tab_ == InspectorTab::General) {
        const float transfer_h = std::min(126.0F, body.height() * 0.54F);
        const SkRect transfer_box =
            SkRect::MakeXYWH(body.left(), body.top(), body.width(), transfer_h);
        DrawGroupBox(canvas, transfer_box, "Transfer", font_header_, palette_);

        const float col_w = std::max(140.0F, (transfer_box.width() - 28.0F) * 0.333F);
        const float ty = transfer_box.top() + 18.0F;
        auto draw_pair = [&](float px, float py, std::string_view k, std::string_view v,
                             ColorRgba vc) {
            DrawTextBox(canvas, k, font_small_, palette_.text_muted,
                        SkRect::MakeXYWH(px, py, 86.0F, 18.0F));
            DrawTextBox(canvas, v, font_small_, vc,
                        SkRect::MakeXYWH(px + 86.0F, py, col_w - 90.0F, 18.0F), TextAlign::Left,
                        true);
        };

        const double ratio = selected->verified_bytes > 0
                                 ? static_cast<double>(selected->uploaded_bytes) /
                                       static_cast<double>(selected->verified_bytes)
                                 : 0.0;
        char ratio_buf[24]{};
        std::snprintf(ratio_buf, sizeof(ratio_buf), "%.2f", ratio);

        const std::uint64_t eta =
            selected->eta_seconds > 0 ? static_cast<std::uint64_t>(selected->eta_seconds) : 0ULL;
        draw_pair(transfer_box.left() + 10.0F, ty, "Downloaded:",
                  FormatBytes(selected->verified_bytes) + " / " +
                      FormatBytes(selected->wanted_bytes),
                  palette_.text_primary);
        draw_pair(transfer_box.left() + 10.0F, ty + 20.0F,
                  "Uploaded:", FormatBytes(selected->uploaded_bytes), palette_.text_primary);

        draw_pair(transfer_box.left() + 10.0F + col_w, ty, "Down Speed:",
                  FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, selected->download_bps))),
                  palette_.status_downloading);
        draw_pair(transfer_box.left() + 10.0F + col_w, ty + 20.0F, "Up Speed:",
                  FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, selected->upload_bps))),
                  palette_.status_seeding);

        draw_pair(transfer_box.left() + 10.0F + col_w * 2.0F, ty, "Share Ratio:", ratio_buf,
                  palette_.text_primary);
        draw_pair(transfer_box.left() + 10.0F + col_w * 2.0F, ty + 20.0F, "ETA:", FormatEta(eta),
                  palette_.text_secondary);

        const float heatmap_y = ty + 44.0F;
        if (transfer_box.bottom() - heatmap_y >= 24.0F) {
            DrawPieceHeatmap(
                canvas,
                SkRect::MakeLTRB(transfer_box.left() + 10.0F, heatmap_y,
                                 transfer_box.right() - 10.0F,
                                 std::min(transfer_box.bottom() - 8.0F, heatmap_y + 42.0F)),
                selected->have_pieces, selected->piece_availability, palette_, &font_small_);
        }

        const SkRect info_box = SkRect::MakeLTRB(body.left(), transfer_box.bottom() + 8.0F,
                                                 body.right(), body.bottom());
        if (info_box.height() >= 44.0F) {
            DrawGroupBox(canvas, info_box, "Information", font_header_, palette_);
            const float iy = info_box.top() + 18.0F;
            const std::string_view fmt_label =
                selected->version == TorrentVersion::Hybrid
                    ? "Hybrid (v1 + v2)"
                    : (selected->version == TorrentVersion::V2 ? "v2" : "v1");
            const float half_w = std::max(180.0F, (info_box.width() - 28.0F) * 0.5F);
            DrawTextBox(canvas, "Save Path:", font_small_, palette_.text_muted,
                        SkRect::MakeXYWH(info_box.left() + 10.0F, iy, 76.0F, 18.0F));
            DrawTextBox(canvas, selected->save_path, font_small_, palette_.text_primary,
                        SkRect::MakeXYWH(info_box.left() + 86.0F, iy, half_w - 86.0F, 18.0F),
                        TextAlign::Left, true);
            DrawTextBox(canvas, "Info Hash:", font_small_, palette_.text_muted,
                        SkRect::MakeXYWH(info_box.left() + 14.0F + half_w, iy, 72.0F, 18.0F));
            DrawTextBox(
                canvas, selected->info_hash_hex + " (" + std::string(fmt_label) + ")", font_small_,
                palette_.text_secondary,
                SkRect::MakeXYWH(info_box.left() + 86.0F + half_w, iy, half_w - 86.0F, 18.0F),
                TextAlign::Left, true);
            if (info_box.height() >= 68.0F) {
                inspector_seq_checkbox_rect_ =
                    SkRect::MakeXYWH(info_box.left() + 10.0F, iy + 22.0F, 148.0F, 22.0F);
                seq_checkbox_anim_.SetTarget(selected->sequential ? 1.0F : 0.0F);
                DrawCheckbox(canvas, inspector_seq_checkbox_rect_, selected->sequential,
                             "Sequential order", font_body_, palette_, seq_checkbox_anim_.current);
                AddTooltipZone(inspector_seq_checkbox_rect_, "Download pieces in sequential order");

                inspector_first_last_rect_ = SkRect::MakeXYWH(
                    inspector_seq_checkbox_rect_.right() + 10.0F, iy + 22.0F, 148.0F, 22.0F);
                first_last_anim_.SetTarget(selected->first_last_piece_priority ? 1.0F : 0.0F);
                DrawCheckbox(canvas, inspector_first_last_rect_,
                             selected->first_last_piece_priority, "First/last pieces", font_body_,
                             palette_, first_last_anim_.current);
                AddTooltipZone(inspector_first_last_rect_,
                               "Prioritize first and last pieces of each file");

                inspector_super_seed_rect_ = SkRect::MakeXYWH(
                    inspector_first_last_rect_.right() + 10.0F, iy + 22.0F, 132.0F, 22.0F);
                super_seed_anim_.SetTarget(selected->super_seeding ? 1.0F : 0.0F);
                DrawCheckbox(canvas, inspector_super_seed_rect_, selected->super_seeding,
                             "Super seeding", font_body_, palette_, super_seed_anim_.current);
                AddTooltipZone(inspector_super_seed_rect_,
                               "Initial seeding mode (BEP 16): upload rare pieces one at a time");

                if (!selected->error_message.empty() &&
                    info_box.right() - inspector_super_seed_rect_.right() >= 120.0F) {
                    DrawTextBox(canvas, "Error: " + selected->error_message, font_small_,
                                palette_.status_error,
                                SkRect::MakeLTRB(inspector_super_seed_rect_.right() + 10.0F,
                                                 iy + 24.0F, info_box.right() - 10.0F, iy + 42.0F),
                                TextAlign::Left, true);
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
    const SkRect table_area = area.makeInset(1.0F, 1.0F);
    const SkRect sub_hdr =
        SkRect::MakeXYWH(table_area.left(), table_area.top(), table_area.width(), kSubHdrH);
    SkPaint hdr_bg;
    hdr_bg.setColor(ToSkColor(palette_.bg_elevated));
    canvas->drawRect(sub_hdr, hdr_bg);
    SkPaint hdr_sep;
    hdr_sep.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawLine(sub_hdr.left(), sub_hdr.bottom(), sub_hdr.right(), sub_hdr.bottom(), hdr_sep);

    const SkRect list_body = SkRect::MakeLTRB(table_area.left(), sub_hdr.bottom() + 2.0F,
                                              table_area.right(), table_area.bottom());
    if (list_body.height() <= 8.0F) {
        return;
    }

    if (inspector_tab_ == InspectorTab::Trackers) {
        DrawTextBox(canvas, "URL", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.56F,
                                     kSubHdrH));
        DrawTextBox(canvas, "Status", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.58F, sub_hdr.top(),
                                     sub_hdr.width() * 0.26F, kSubHdrH));
        DrawTextBox(canvas, "Seeds / Peers", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.85F, sub_hdr.top(),
                                     sub_hdr.width() * 0.14F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::HttpSources) {
        DrawTextBox(canvas, "WebSeed URL", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.58F,
                                     kSubHdrH));
        DrawTextBox(canvas, "Status", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.60F, sub_hdr.top(),
                                     sub_hdr.width() * 0.24F, kSubHdrH));
        DrawTextBox(canvas, "Down Speed", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.85F, sub_hdr.top(),
                                     sub_hdr.width() * 0.14F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::Peers) {
        DrawTextBox(canvas, "IP / Address", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.22F,
                                     kSubHdrH));
        DrawTextBox(canvas, "Connection", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.23F, sub_hdr.top(),
                                     sub_hdr.width() * 0.10F, kSubHdrH));
        DrawTextBox(canvas, "Client", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.34F, sub_hdr.top(),
                                     sub_hdr.width() * 0.24F, kSubHdrH));
        DrawTextBox(canvas, "Down Speed", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.59F, sub_hdr.top(),
                                     sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Up Speed", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.74F, sub_hdr.top(),
                                     sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Progress", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.89F, sub_hdr.top(),
                                     sub_hdr.width() * 0.10F, kSubHdrH));
    } else if (inspector_tab_ == InspectorTab::Content) {
        DrawTextBox(canvas, "Name", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + 4.0F, sub_hdr.top(), sub_hdr.width() * 0.52F,
                                     kSubHdrH));
        DrawTextBox(canvas, "Total Size", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.54F, sub_hdr.top(),
                                     sub_hdr.width() * 0.14F, kSubHdrH));
        DrawTextBox(canvas, "Progress", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.left() + sub_hdr.width() * 0.70F, sub_hdr.top(),
                                     sub_hdr.width() * 0.16F, kSubHdrH));
        DrawTextBox(canvas, "Priority", font_small_, palette_.text_muted,
                    SkRect::MakeXYWH(sub_hdr.right() - 72.0F, sub_hdr.top(), 72.0F, kSubHdrH));
    }

    canvas->save();
    canvas->clipRect(list_body);
    constexpr float kRowH = 24.0F;

    if (inspector_tab_ == InspectorTab::Trackers) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->trackers.size()) * kRowH,
                                    list_body.height());
        if (selected->trackers.empty()) {
            DrawTextBox(canvas, "No trackers configured", font_small_, palette_.text_muted,
                        list_body, TextAlign::Center, true);
        }
        const auto vis = ComputeVisibleRows(selected->trackers.size(), kRowH,
                                            inspector_scroll_.offset_y, list_body.height());
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float y =
                list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            const auto& tr = selected->trackers[i];
            DrawTextBox(
                canvas, tr.url, font_body_, palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.56F, kRowH),
                TextAlign::Left, true);
            DrawTextBox(canvas, tr.status, font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.58F, y,
                                         list_body.width() * 0.26F, kRowH),
                        TextAlign::Left, true);
            const std::string counts =
                std::to_string(tr.seeders) + " / " + std::to_string(tr.leechers);
            DrawTextBox(canvas, counts, font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.85F, y,
                                         list_body.width() * 0.14F, kRowH),
                        TextAlign::Left, true);
        }
    } else if (inspector_tab_ == InspectorTab::HttpSources) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->web_seeds.size()) * kRowH,
                                    list_body.height());
        if (selected->web_seeds.empty()) {
            DrawTextBox(canvas, "No HTTP sources / WebSeeds configured", font_small_,
                        palette_.text_muted, list_body, TextAlign::Center, true);
        }
        const auto vis = ComputeVisibleRows(selected->web_seeds.size(), kRowH,
                                            inspector_scroll_.offset_y, list_body.height());
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float y =
                list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            const auto& ws = selected->web_seeds[i];
            DrawTextBox(
                canvas, ws.url, font_body_, palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.58F, kRowH),
                TextAlign::Left, true);
            DrawTextBox(canvas, ws.status, font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.60F, y,
                                         list_body.width() * 0.24F, kRowH),
                        TextAlign::Left, true);
            DrawTextBox(canvas,
                        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, ws.download_bps))),
                        font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.85F, y,
                                         list_body.width() * 0.14F, kRowH),
                        TextAlign::Left, true);
        }
    } else if (inspector_tab_ == InspectorTab::Peers) {
        peer_row_rects_.clear();
        inspector_scroll_.SetBounds(static_cast<float>(selected->peers.size()) * kRowH,
                                    list_body.height());
        if (selected->peers.empty()) {
            DrawTextBox(canvas, "No connected peers", font_small_, palette_.text_muted, list_body,
                        TextAlign::Center, true);
        }
        const auto vis = ComputeVisibleRows(selected->peers.size(), kRowH,
                                            inspector_scroll_.offset_y, list_body.height());
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& p = selected->peers[i];
            const float y =
                list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            peer_row_rects_.push_back(SidebarLabelItem{
                p.address, SkRect::MakeXYWH(list_body.left(), y, list_body.width(), kRowH)});
            DrawTextBox(
                canvas, p.address, font_body_, palette_.text_primary,
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.22F, kRowH),
                TextAlign::Left, true);
            std::string_view proto_str = "TCP";
            if (p.transport == TransportKind::Utp) {
                proto_str = "uTP";
            } else if (p.transport == TransportKind::Socks5Tcp) {
                proto_str = "SOCKS5";
            }
            DrawTextBox(canvas, proto_str, font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.23F, y,
                                         list_body.width() * 0.10F, kRowH),
                        TextAlign::Left, true);
            DrawTextBox(canvas, p.client + (p.encrypted ? " (MSE)" : ""), font_small_,
                        palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.34F, y,
                                         list_body.width() * 0.24F, kRowH),
                        TextAlign::Left, true);
            DrawTextBox(canvas,
                        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.download_bps))),
                        font_small_, palette_.text_primary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.59F, y,
                                         list_body.width() * 0.14F, kRowH),
                        TextAlign::Left, true);
            DrawTextBox(canvas,
                        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, p.upload_bps))),
                        font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.74F, y,
                                         list_body.width() * 0.14F, kRowH),
                        TextAlign::Left, true);
            char pct[16]{};
            std::snprintf(pct, sizeof(pct), "%.0f%%", p.progress * 100.0);
            DrawTextBox(canvas, pct, font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.89F, y,
                                         list_body.width() * 0.10F, kRowH),
                        TextAlign::Left, true);
        }
    } else if (inspector_tab_ == InspectorTab::Content) {
        inspector_scroll_.SetBounds(static_cast<float>(selected->files.size()) * kRowH,
                                    list_body.height());
        if (selected->files.empty()) {
            DrawTextBox(canvas, "Metadata pending", font_small_, palette_.text_muted, list_body,
                        TextAlign::Center, true);
        }
        file_checkbox_rects_.assign(selected->files.size(), SkRect::MakeEmpty());
        file_priority_rects_.assign(selected->files.size(), SkRect::MakeEmpty());
        file_row_rects_.assign(selected->files.size(), SkRect::MakeEmpty());
        if (file_anim_torrent_id_ != selected->id ||
            file_check_anims_.size() != selected->files.size()) {
            file_anim_torrent_id_ = selected->id;
            file_check_anims_.assign(selected->files.size(), AnimatedFloat{});
            for (std::size_t i = 0; i < selected->files.size(); ++i) {
                file_check_anims_[i].Snap(selected->files[i].priority != FilePriority::Skip ? 1.0F
                                                                                            : 0.0F);
            }
        }
        const auto vis = ComputeVisibleRows(selected->files.size(), kRowH,
                                            inspector_scroll_.offset_y, list_body.height());
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const auto& f = selected->files[i];
            const float y =
                list_body.top() + static_cast<float>(i) * kRowH - inspector_scroll_.offset_y;
            file_row_rects_[i] =
                SkRect::MakeXYWH(list_body.left(), y, list_body.width() - 88.0F, kRowH);
            const SkRect cb =
                SkRect::MakeXYWH(list_body.left() + 4.0F, y, list_body.width() * 0.52F, kRowH);
            file_checkbox_rects_[i] = cb;
            const bool file_wanted = (f.priority != FilePriority::Skip);
            file_check_anims_[i].SetTarget(file_wanted ? 1.0F : 0.0F);
            DrawCheckbox(canvas, cb, file_wanted, f.relative_path, font_body_, palette_,
                         file_check_anims_[i].current);

            DrawTextBox(canvas, FormatBytes(f.length), font_small_, palette_.text_secondary,
                        SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.54F, y,
                                         list_body.width() * 0.14F, kRowH),
                        TextAlign::Left, true);

            const double fprog = f.length > 0 ? static_cast<double>(f.completed_bytes) /
                                                    static_cast<double>(f.length)
                                              : 1.0;
            DrawProgressBar(canvas,
                            SkRect::MakeXYWH(list_body.left() + list_body.width() * 0.70F, y,
                                             list_body.width() * 0.16F, kRowH),
                            fprog, palette_.accent_primary, font_small_, palette_, true);

            const SkRect pri_rect =
                SkRect::MakeXYWH(list_body.right() - 84.0F, y + 2.0F, 84.0F, kRowH - 4.0F);
            file_priority_rects_[i] = pri_rect;
            DrawDropdownTrigger(canvas, pri_rect, PriorityText(f.priority), font_small_, palette_,
                                pri_rect.contains(mouse_x_, mouse_y_),
                                active_dropdown_.open && active_dropdown_.id == 2 &&
                                    dropdown_file_torrent_id_ == selected->id &&
                                    dropdown_file_index_ == i,
                                true);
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
        {"General", IconId::Info, palette_.icon_blue,
         "General â€” Transfer stats, piece map, and info"},
        {"Trackers", IconId::Globe, palette_.icon_blue,
         "Trackers â€” Announce URLs and peer counts"},
        {"Peers", IconId::Users, palette_.icon_teal, "Peers â€” Connected peers and transport"},
        {"HTTP Sources", IconId::Globe, palette_.icon_blue, "HTTP Sources â€” WebSeeds"},
        {"Content", IconId::FileText, palette_.icon_orange, "Content â€” File list and priorities"},
        {"Speed", IconId::BarChart, palette_.icon_green, "Speed â€” Live bandwidth chart"},
    }};

    float lx = area.left();
    for (std::size_t i = 0; i < 5U; ++i) {
        const float w = std::ceil(font_body_.measureText(
                            kTabs[i].label.data(), kTabs[i].label.size(), SkTextEncoding::kUTF8)) +
                        38.0F;
        inspector_tab_rects_[i] = SkRect::MakeXYWH(lx, area.top(), w, area.height());
        const bool active = inspector_open_ && (static_cast<std::size_t>(inspector_tab_) == i);
        const bool hovered = inspector_tab_rects_[i].contains(mouse_x_, mouse_y_);
        DrawClassicTabButton(canvas, inspector_tab_rects_[i], kTabs[i].label, kTabs[i].icon,
                             kTabs[i].icon_color, font_body_, palette_, active, hovered, true);
        AddTooltipZone(inspector_tab_rects_[i], std::string(kTabs[i].tip));
        lx += w;
    }

    const float speed_w =
        std::ceil(font_body_.measureText(kTabs[5].label.data(), kTabs[5].label.size(),
                                         SkTextEncoding::kUTF8)) +
        38.0F;
    inspector_tab_rects_[5] =
        SkRect::MakeXYWH(area.right() - speed_w, area.top(), speed_w, area.height());
    const bool speed_active = inspector_open_ && (inspector_tab_ == InspectorTab::Speed);
    DrawClassicTabButton(canvas, inspector_tab_rects_[5], kTabs[5].label, kTabs[5].icon,
                         kTabs[5].icon_color, font_body_, palette_, speed_active,
                         inspector_tab_rects_[5].contains(mouse_x_, mouse_y_), true);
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

    auto draw_right_metric = [&](std::string_view text, IconId icon, ColorRgba icon_col,
                                 std::string_view tip) {
        const float tw = font_small_.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
        const float box_w = tw + 22.0F;
        rx -= box_w;
        const SkRect metric_r = SkRect::MakeXYWH(rx, y, box_w, h);
        const SkRect ico = SkRect::MakeXYWH(rx + 2.0F, y + (h - 12.0F) * 0.5F, 12.0F, 12.0F);
        DrawIcon(canvas, icon, ico, icon_col, 1.7F);
        DrawTextBox(canvas, text, font_small_, palette_.text_secondary,
                    SkRect::MakeXYWH(rx + 18.0F, y, tw + 4.0F, h), TextAlign::Left, true);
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
    draw_right_metric(up_str, IconId::ArrowUp, palette_.icon_blue,
                      "Global upload speed (session total)");

    const std::string down_str =
        FormatSpeed(static_cast<std::uint64_t>(std::max(0.0, snap.total_download_bps))) + " (" +
        FormatBytes(sum_down) + ")";
    draw_right_metric(down_str, IconId::ArrowDown, palette_.icon_green,
                      "Global download speed (session total)");

    status_alt_btn_rect_ = SkRect::MakeXYWH(rx - 26.0F, y + 2.0F, 24.0F, h - 4.0F);
    DrawIconButton(canvas, status_alt_btn_rect_, IconId::SpeedLimit, palette_,
                   status_alt_btn_rect_.contains(mouse_x_, mouse_y_), snap.alt_speed_active, true,
                   false, -1.0F, snap.alt_speed_active ? palette_.icon_orange : palette_.icon_teal);
    AddTooltipZone(status_alt_btn_rect_,
                   snap.alt_speed_active ? "Alternative speed limits enabled (click to disable)"
                                         : "Alternative speed limits disabled (click to enable)");
    rx -= 32.0F;
    canvas->drawLine(rx, y + 4.0F, rx, y + h - 4.0F, sep);
    rx -= 8.0F;

    const ColorRgba conn_col = snap.proxy_active ? palette_.icon_orange : palette_.icon_green;
    const std::string_view conn_str = snap.proxy_active ? "Proxy Active" : "Direct";
    draw_right_metric(conn_str, IconId::Globe, conn_col,
                      snap.proxy_active ? "Connections routed via SOCKS5 proxy"
                                        : "Direct peer connections");

    const std::string dht_str = "DHT: " + std::to_string(snap.dht_nodes) + " nodes";
    draw_right_metric(dht_str, IconId::Activity, palette_.icon_blue,
                      "Connected DHT routing table nodes");
}

} // namespace harbour
