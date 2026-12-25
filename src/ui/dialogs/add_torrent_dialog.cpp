#include "ui/dialogs/add_torrent_dialog.hpp"

#include "platform/file.hpp"
#include "torrent/magnet_uri.hpp"
#include "ui/layout/desktop_helpers.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {
namespace {
std::string PathText(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::filesystem::path PathFromText(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
} // namespace

void AddTorrentDialog::OpenTorrent(std::filesystem::path torrent_path, TorrentMeta meta,
                                   std::filesystem::path default_save_dir,
                                   std::vector<CategoryConfig> categories, bool default_auto_tmm,
                                   std::string last_save_dir) {
    mode_ = Mode::TorrentFile;
    torrent_path_ = std::move(torrent_path);
    meta_ = std::move(meta);
    categories_ = std::move(categories);
    selected_category_idx_ = 0U;
    default_save_dir_ = default_save_dir;
    manual_save_dir_ =
        last_save_dir.empty() ? PathText(default_save_dir_) : std::move(last_save_dir);
    auto_tmm_ = default_auto_tmm;
    start_paused_ = false;
    completion_mode_ = CompletionModeOverride::Global;
    auto_tmm_anim_.Snap(auto_tmm_ ? 1.0F : 0.0F);
    selected_files_.assign(meta_.files.size(), true);
    file_anims_.assign(meta_.files.size(), AnimatedFloat{});
    for (auto& anim : file_anims_) {
        anim.Snap(1.0F);
    }
    save_dir_input_.SetText((auto_tmm_ ? PathText(default_save_dir_) : manual_save_dir_));
    save_dir_input_.placeholder = "Download folder path";
    save_dir_input_.Blur();
    magnet_input_.SetText({});
    magnet_input_.Blur();
    dropdown_.Close();
    file_scroll_ = {};
    error_text_.clear();
    submission_.reset();
    file_tree_.ResetCollapsed();
    RebuildFileTree();
    cached_disk_space_path_.clear();
    RefreshDiskSpace();
}

void AddTorrentDialog::RefreshDiskSpace() noexcept {
    if (cached_disk_space_path_ == save_dir_input_.text) {
        return;
    }
    cached_disk_space_path_ = save_dir_input_.text;
    cached_free_bytes_.reset();
    try {
        const auto target =
            save_dir_input_.text.empty() ? default_save_dir_ : PathFromText(save_dir_input_.text);
        if (const auto info = QueryDiskSpace(target)) {
            cached_free_bytes_ = info->available_bytes;
        }
    } catch (const std::filesystem::filesystem_error&) {
        // Text can be temporarily invalid during editing.
    }
}

void AddTorrentDialog::RebuildFileTree() {
    std::vector<std::string> path_backing;
    path_backing.reserve(meta_.files.size());
    std::vector<FileTreeEntryInput> entries;
    entries.reserve(meta_.files.size());
    for (std::size_t i = 0; i < meta_.files.size(); ++i) {
        if (meta_.files[i].is_pad) {
            path_backing.emplace_back();
            entries.push_back(FileTreeEntryInput{});
            continue;
        }
        path_backing.push_back(meta_.files[i].relative_path.generic_string());
        const bool sel = (i < selected_files_.size()) && selected_files_[i];
        entries.push_back(FileTreeEntryInput{
            .relative_path = path_backing.back(),
            .length = meta_.files[i].length,
            .completed_bytes = 0,
            .priority = sel ? FilePriority::Normal : FilePriority::Skip,
        });
    }
    file_tree_.Rebuild(entries);
}

void AddTorrentDialog::OpenMagnet(std::filesystem::path default_save_dir, std::string initial_text,
                                  std::vector<CategoryConfig> categories, bool default_auto_tmm,
                                  std::string last_save_dir) {
    mode_ = Mode::MagnetUri;
    torrent_path_.clear();
    meta_ = {};
    categories_ = std::move(categories);
    selected_category_idx_ = 0U;
    default_save_dir_ = default_save_dir;
    manual_save_dir_ =
        last_save_dir.empty() ? PathText(default_save_dir_) : std::move(last_save_dir);
    auto_tmm_ = default_auto_tmm;
    start_paused_ = false;
    completion_mode_ = CompletionModeOverride::Global;
    auto_tmm_anim_.Snap(auto_tmm_ ? 1.0F : 0.0F);
    selected_files_.clear();
    save_dir_input_.SetText((auto_tmm_ ? PathText(default_save_dir_) : manual_save_dir_));
    save_dir_input_.placeholder = "Download folder path";
    save_dir_input_.Blur();
    magnet_input_.SetText(std::move(initial_text));
    magnet_input_.placeholder = "Paste magnet:?xt=urn:btih:... URI";
    magnet_input_.Focus(true);
    dropdown_.Close();
    file_scroll_ = {};
    error_text_.clear();
    submission_.reset();
    file_tree_.ResetCollapsed();
    RebuildFileTree();
    cached_disk_space_path_.clear();
    RefreshDiskSpace();
}

void AddTorrentDialog::ApplyMetadataPreview(TorrentMeta meta) {
    if (mode_ != Mode::MagnetUri) {
        return;
    }
    meta_ = std::move(meta);
    selected_files_.assign(meta_.files.size(), true);
    if (auto parsed = ParseMagnetUri(magnet_input_.text);
        parsed.has_value() && !parsed->select_only.empty()) {
        for (std::size_t i = 0; i < meta_.files.size(); ++i) {
            selected_files_[i] =
                !meta_.files[i].is_pad && IsFileSelectedByMagnet(i, parsed->select_only);
        }
    }
    file_anims_.assign(meta_.files.size(), AnimatedFloat{});
    for (auto& anim : file_anims_) {
        anim.Snap(1.0F);
    }
    dropdown_.Close();
    file_scroll_ = {};
    file_tree_.ResetCollapsed();
    RebuildFileTree();
}

std::string AddTorrentDialog::MagnetInfoHashHex() const {
    if (mode_ != Mode::MagnetUri) {
        return {};
    }
    if (auto parsed = ParseMagnetUri(magnet_input_.text); parsed.has_value()) {
        return ToHex(parsed->info_hash);
    }
    return {};
}

void AddTorrentDialog::Close() noexcept {
    mode_ = Mode::Hidden;
    dropdown_.Close();
    error_text_.clear();
}

void AddTorrentDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                            const ThemePalette& palette, bool cursor_visible) {
    if (!IsOpen() || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    const auto [cancel_r, ok_r] = ComputeDialogFooterButtons(win_w, win_h, 92.0F, 88.0F);
    cancel_btn_ = ToSkRect(cancel_r);
    ok_btn_ = ToSkRect(ok_r);

    const float left_w = std::clamp(body.width() * 0.42F, 280.0F, 340.0F);
    const SkRect left_pane =
        SkRect::MakeLTRB(body.left(), body.top(), body.left() + left_w, body.bottom());
    const SkRect right_pane =
        SkRect::MakeLTRB(left_pane.right() + 10.0F, body.top(), body.right(), body.bottom());

    const float info_h = 128.0F;
    const SkRect info_box =
        SkRect::MakeXYWH(left_pane.left(), left_pane.top(), left_pane.width(), info_h);
    const float lx = info_box.left() + DialogMetrics::kGroupPad;
    const float lw = std::max(40.0F, info_box.width() - 2.0F * DialogMetrics::kGroupPad);

    std::vector<std::size_t> visible_files;
    visible_files.reserve(meta_.files.size());
    std::uint64_t selected_bytes = 0ULL;
    std::size_t selected_count = 0U;
    for (std::size_t i = 0; i < meta_.files.size(); ++i) {
        if (!meta_.files[i].is_pad) {
            visible_files.push_back(i);
            if (i < selected_files_.size() && selected_files_[i]) {
                ++selected_count;
                selected_bytes += meta_.files[i].length;
            }
        }
    }

    input_font_ = fonts.body;
    if (mode_ == Mode::MagnetUri) {
        DrawGroupBox(canvas, info_box, "Magnet Link", fonts.body, palette);
        float ly = info_box.top() + DialogMetrics::kGroupTopOffset;
        DrawTextBox(canvas, "URI", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(lx, ly, lw, 16.0F), TextAlign::Left, false);
        ly += 18.0F;
        magnet_rect_ = SkRect::MakeXYWH(lx, ly, lw, DialogMetrics::kInputH);
        DrawSearchInput(canvas, magnet_rect_, magnet_input_, fonts.body, palette, cursor_visible);
        ly += DialogMetrics::kInputH + 8.0F;

        if (!magnet_input_.text.empty()) {
            if (auto parsed = ParseMagnetUri(magnet_input_.text); parsed.has_value()) {
                const std::string dn =
                    parsed->display_name.empty() ? ToHex(parsed->info_hash) : parsed->display_name;
                const std::string info_line =
                    dn + "  (" + std::to_string(parsed->trackers.size()) + " trackers)";
                DrawTextBox(canvas, info_line, fonts.small, palette.text_secondary,
                            SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left, true);
            } else {
                DrawTextBox(canvas, "Invalid magnet URI", fonts.small, palette.status_error,
                            SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left, true);
            }
        } else {
            DrawTextBox(canvas, "Paste a magnet:?xt=urn:btih:... or urn:btmh:... link", fonts.small,
                        palette.text_muted, SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left,
                        true);
        }
    } else {
        magnet_rect_ = SkRect::MakeEmpty();
        DrawGroupBox(canvas, info_box, "Torrent Information", fonts.body, palette);
        float ly = info_box.top() + DialogMetrics::kGroupTopOffset;
        DrawTextBox(canvas, meta_.name, fonts.body, palette.text_primary,
                    SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left, true);
        ly += 20.0F;
        DrawTextBox(canvas,
                    "Size: " + FormatBytes(meta_.PayloadTotalBytes()) + " (" +
                        std::to_string(visible_files.size()) + " files)",
                    fonts.small, palette.text_secondary, SkRect::MakeXYWH(lx, ly, lw, 18.0F),
                    TextAlign::Left, true);
        ly += 18.0F;
        DrawTextBox(canvas, "Piece size: " + FormatBytes(meta_.piece_length), fonts.small,
                    palette.text_secondary, SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left,
                    true);
        ly += 18.0F;
        DrawTextBox(canvas, "Hash: " + meta_.InfoHashHex(), fonts.small, palette.text_muted,
                    SkRect::MakeXYWH(lx, ly, lw, 18.0F), TextAlign::Left, true);
    }

    const SkRect opts_box =
        SkRect::MakeLTRB(left_pane.left(), info_box.bottom() + DialogMetrics::kSectionGap,
                         left_pane.right(), left_pane.bottom());
    DrawGroupBox(canvas, opts_box, "Download Options", fonts.body, palette);
    float oy = opts_box.top() + DialogMetrics::kGroupTopOffset;
    auto_tmm_box_ = SkRect::MakeXYWH(lx, oy, lw, 22.0F);
    auto_tmm_anim_.SetTarget(auto_tmm_ ? 1.0F : 0.0F);
    DrawCheckbox(canvas, auto_tmm_box_, auto_tmm_, "Automatic Torrent Management", fonts.body,
                 palette, auto_tmm_anim_.current);
    oy += 26.0F;
    DrawTextBox(canvas, "Save at", fonts.small, palette.text_secondary,
                SkRect::MakeXYWH(lx, oy, lw, 16.0F), TextAlign::Left, false);
    oy += 18.0F;
    save_rect_ = SkRect::MakeXYWH(lx, oy, lw - 86.0F, DialogMetrics::kInputH);
    browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 6.0F, oy, 80.0F, DialogMetrics::kInputH);
    DrawSearchInput(canvas, save_rect_, save_dir_input_, fonts.body, palette, cursor_visible);
    DrawToolbarButton(canvas, browse_btn_, "Browse", fonts.body, palette,
                      browse_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    oy += DialogMetrics::kInputH + 10.0F;

    if (!categories_.empty()) {
        const std::string cat_label = selected_category_idx_ == 0U
                                          ? std::string("None")
                                          : categories_[selected_category_idx_ - 1U].name;
        DrawTextBox(canvas, "Category", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(lx, oy, 68.0F, DialogMetrics::kInputH), TextAlign::Left,
                    false);
        category_btn_ =
            SkRect::MakeXYWH(lx + 72.0F, oy, std::max(100.0F, lw - 72.0F), DialogMetrics::kInputH);
        DrawDropdownTrigger(canvas, category_btn_, cat_label, fonts.body, palette,
                            category_btn_.contains(mouse_x_, mouse_y_),
                            dropdown_.open && dropdown_.id == 1, true);
        oy += DialogMetrics::kInputH + 10.0F;
    } else {
        category_btn_ = SkRect::MakeEmpty();
    }
    start_paused_box_ = SkRect::MakeXYWH(lx, oy, lw, 22.0F);
    DrawCheckbox(canvas, start_paused_box_, start_paused_, "Start paused", fonts.body, palette);
    oy += 26.0F;
    const std::array<std::string_view, 3> labels{"Use global", "Seed", "Pause on complete"};
    DrawTextBox(canvas, "After download", fonts.small, palette.text_secondary,
                SkRect::MakeXYWH(lx, oy, 94.0F, 26.0F));
    after_download_btn_ = SkRect::MakeXYWH(lx + 98.0F, oy, lw - 98.0F, 26.0F);
    DrawDropdownTrigger(canvas, after_download_btn_,
                        labels[static_cast<std::size_t>(completion_mode_)], fonts.body, palette,
                        after_download_btn_.contains(mouse_x_, mouse_y_),
                        dropdown_.open && dropdown_.id == 2);
    oy += 32.0F;
    const auto disk_status = FormatDiskSpaceStatus(selected_bytes, cached_free_bytes_);
    DrawTextBox(canvas, disk_status.text, fonts.small,
                disk_status.low_space ? palette.status_error : palette.text_secondary,
                SkRect::MakeXYWH(lx, oy, lw, 18.0F), TextAlign::Left, true);

    DrawGroupBox(canvas, right_pane, "Torrent Contents", fonts.body, palette);
    const float rx = right_pane.left() + DialogMetrics::kGroupPad;
    const float rw = std::max(40.0F, right_pane.width() - 2.0F * DialogMetrics::kGroupPad);
    const float list_top = right_pane.top() + DialogMetrics::kGroupTopOffset;
    const float bar_y = right_pane.bottom() - DialogMetrics::kGroupPad - 24.0F;

    const auto& tree_rows = file_tree_.VisibleRows();
    const bool has_files = !tree_rows.empty();
    select_all_btn_ = SkRect::MakeXYWH(rx, bar_y, 82.0F, 24.0F);
    select_none_btn_ = SkRect::MakeXYWH(select_all_btn_.right() + 6.0F, bar_y, 88.0F, 24.0F);
    DrawToolbarButton(canvas, select_all_btn_, "Select All", fonts.small, palette,
                      has_files && select_all_btn_.contains(mouse_x_, mouse_y_), false, has_files);
    DrawToolbarButton(canvas, select_none_btn_, "Select None", fonts.small, palette,
                      has_files && select_none_btn_.contains(mouse_x_, mouse_y_), false, has_files);
    const std::string summary =
        has_files ? (std::to_string(selected_count) + " / " + std::to_string(visible_files.size()) +
                     " (" + FormatBytes(selected_bytes) + ")")
                  : std::string();
    DrawTextBox(canvas, summary, fonts.small, palette.text_secondary,
                SkRect::MakeLTRB(select_none_btn_.right() + 8.0F, bar_y, rx + rw, bar_y + 24.0F),
                TextAlign::Right, true);

    const SkRect frame_rect = SkRect::MakeLTRB(rx, list_top, rx + rw, bar_y - 8.0F);
    DrawInsetListFrame(canvas, frame_rect, palette);

    constexpr float kHdrH = 22.0F;
    const SkRect hdr_rect = SkRect::MakeXYWH(frame_rect.left() + 1.0F, frame_rect.top() + 1.0F,
                                             frame_rect.width() - 2.0F, kHdrH);
    SkPaint hdr_bg;
    hdr_bg.setColor(ToSkColor(palette.bg_sidebar));
    canvas->drawRect(hdr_rect, hdr_bg);
    SkPaint hdr_line;
    hdr_line.setColor(ToSkColor(palette.border_subtle));
    canvas->drawLine(hdr_rect.left(), hdr_rect.bottom(), hdr_rect.right(), hdr_rect.bottom(),
                     hdr_line);
    const float hdr_sb_inset = file_scroll_.ScrollbarInset(12.0F);
    DrawTextBox(canvas, "Name", fonts.small, palette.text_muted,
                SkRect::MakeXYWH(hdr_rect.left() + 8.0F, hdr_rect.top(),
                                 std::max(40.0F, hdr_rect.width() - 88.0F - hdr_sb_inset), kHdrH));
    DrawTextBox(
        canvas, "Size", fonts.small, palette.text_muted,
        SkRect::MakeXYWH(hdr_rect.right() - 80.0F - hdr_sb_inset, hdr_rect.top(), 72.0F, kHdrH),
        TextAlign::Right);

    const bool any_folder = std::any_of(tree_rows.begin(), tree_rows.end(),
                                        [](const FileTreeVisibleRow& r) { return r.is_folder; });

    file_list_rect_ = SkRect::MakeLTRB(frame_rect.left() + 1.0F, hdr_rect.bottom(),
                                       frame_rect.right() - 1.0F, frame_rect.bottom() - 1.0F);
    constexpr float kRowH = 22.0F;
    file_scroll_.SetBounds(static_cast<float>(tree_rows.size()) * kRowH, file_list_rect_.height());
    const auto vis = ComputeVisibleRows(tree_rows.size(), kRowH, file_scroll_.offset_y,
                                        file_list_rect_.height());

    canvas->save();
    canvas->clipRect(file_list_rect_);
    if (tree_rows.empty()) {
        std::string_view empty_msg;
        input_font_ = fonts.body;
        if (mode_ == Mode::MagnetUri) {
            empty_msg = ParseMagnetUri(magnet_input_.text).has_value()
                            ? "Fetching metadata..."
                            : "Paste a magnet link to preview files";
        } else {
            empty_msg = "No files in torrent metadata";
        }
        if (!empty_msg.empty()) {
            DrawTextBox(canvas, empty_msg, fonts.small, palette.text_muted, file_list_rect_,
                        TextAlign::Center, true);
        }
    }
    for (std::size_t v = vis.first; v < vis.last_exclusive; ++v) {
        const auto& row = tree_rows[v];
        const float row_y =
            file_list_rect_.top() + static_cast<float>(v) * kRowH - file_scroll_.offset_y;
        const SkRect row_rect =
            SkRect::MakeXYWH(file_list_rect_.left(), row_y, file_list_rect_.width(), kRowH);
        if (row_rect.contains(mouse_x_, mouse_y_)) {
            SkPaint hov;
            hov.setColor(ToSkColor(palette.bg_elevated));
            canvas->drawRect(row_rect, hov);
        } else if ((v % 2U) == 1U) {
            SkPaint alt;
            alt.setColor(ToSkColor(palette.bg_surface, 90));
            canvas->drawRect(row_rect, alt);
        }
        const float tree_base_x = file_list_rect_.left() + 6.0F;
        if (any_folder) {
            DrawTreeViewBranches(canvas, tree_base_x, row_y, kRowH, row.depth, row.branch_mask,
                                 row.is_last_sibling, row.is_folder, row.expanded, palette);
        }
        const float check_x =
            tree_base_x + static_cast<float>(row.depth) * 16.0F + (any_folder ? 16.0F : 0.0F);
        const bool is_checked = (row.check_state == TriState::Checked);
        const bool is_indeterminate = (row.check_state == TriState::Indeterminate);
        float ct = is_checked ? 1.0F : 0.0F;
        if (!row.is_folder && row.file_index.has_value() && *row.file_index < file_anims_.size()) {
            file_anims_[*row.file_index].SetTarget(is_checked ? 1.0F : 0.0F);
            ct = file_anims_[*row.file_index].current;
        }
        const SkRect check_only = SkRect::MakeXYWH(check_x, row_y, 18.0F, kRowH);
        DrawCheckbox(canvas, check_only, is_checked, {}, fonts.small, palette, ct,
                     is_indeterminate);

        float text_x = check_x + 20.0F;
        const SkRect ico = SkRect::MakeXYWH(text_x, row_y + 4.5F, 13.0F, 13.0F);
        DrawIcon(canvas, row.is_folder ? IconId::Folder : IconId::FileText, ico,
                 row.is_folder ? palette.icon_orange : palette.text_secondary, 1.5F);
        text_x += 18.0F;

        const float sb_inset = file_scroll_.ScrollbarInset(12.0F);
        const float name_right = file_list_rect_.right() - 82.0F - sb_inset;
        if (name_right > text_x) {
            DrawTextBox(canvas, row.name, fonts.small,
                        row.is_folder ? palette.text_primary : palette.text_secondary,
                        SkRect::MakeLTRB(text_x, row_y, name_right, row_y + kRowH), TextAlign::Left,
                        true);
        }
        DrawTextBox(
            canvas, FormatBytes(row.total_bytes), fonts.small, palette.text_secondary,
            SkRect::MakeXYWH(file_list_rect_.right() - 78.0F - sb_inset, row_y, 70.0F, kRowH),
            TextAlign::Right, true);
    }
    canvas->restore();
    DrawScrollbar(canvas, file_list_rect_, file_scroll_, mouse_x_, mouse_y_, palette);

    DrawClassicDialogFooter(canvas, win_w, win_h, palette, error_text_, &fonts.small,
                            cancel_btn_.left() - 8.0F);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts.body, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    DrawToolbarButton(canvas, ok_btn_, mode_ == Mode::TorrentFile ? "Start" : "Add", fonts.body,
                      palette, ok_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    if (dropdown_.open) {
        DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
    }
}

CursorShape AddTorrentDialog::CursorForPoint(float x, float y) const noexcept {
    if (!IsOpen()) {
        return CursorShape::Arrow;
    }
    if (dropdown_.open) {
        if (dropdown_.HitTestItem(x, y).has_value() || dropdown_.trigger_rect.Contains(x, y)) {
            return CursorShape::Hand;
        }
        return CursorShape::Arrow;
    }
    if ((mode_ == Mode::MagnetUri && magnet_rect_.contains(x, y)) || save_rect_.contains(x, y)) {
        return CursorShape::IBeam;
    }
    if (ok_btn_.contains(x, y) || cancel_btn_.contains(x, y) || browse_btn_.contains(x, y) ||
        after_download_btn_.contains(x, y) || start_paused_box_.contains(x, y) ||
        auto_tmm_box_.contains(x, y) || (!categories_.empty() && category_btn_.contains(x, y)) ||
        (!file_tree_.VisibleRows().empty() &&
         (select_all_btn_.contains(x, y) || select_none_btn_.contains(x, y) ||
          file_list_rect_.contains(x, y)))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool AddTorrentDialog::OnMouseMove(float x, float y) {
    if (!IsOpen()) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    if (magnet_input_.mouse_selecting) {
        (void)HandleTextInputMouseMove(magnet_input_, magnet_rect_, input_font_, x);
    } else if (save_dir_input_.mouse_selecting) {
        (void)HandleTextInputMouseMove(save_dir_input_, save_rect_, input_font_, x);
    }
    if (file_scroll_.scrollbar_dragging) {
        file_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(UiRect{
                                             file_list_rect_.left(), file_list_rect_.top(),
                                             file_list_rect_.width(), file_list_rect_.height()}),
                                         y);
    }
    return true;
}

bool AddTorrentDialog::OnMouseDown(
    float x, float y, const std::function<std::optional<std::filesystem::path>()>& pick_folder) {
    if (!IsOpen()) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (dropdown_.open) {
        if (dropdown_.id == 2) {
            if (const auto hit = dropdown_.HitTestItem(x, y)) {
                completion_mode_ = static_cast<CompletionModeOverride>(*hit);
            }
            dropdown_.Close();
            return true;
        }
        if (category_btn_.contains(x, y)) {
            dropdown_.Close();
            return true;
        }
        if (const auto hit = dropdown_.HitTestItem(x, y)) {
            selected_category_idx_ = *hit;
            if (auto_tmm_) {
                if (selected_category_idx_ == 0U) {
                    save_dir_input_.SetText(PathText(default_save_dir_));
                } else if (selected_category_idx_ - 1U < categories_.size()) {
                    const auto& cat = categories_[selected_category_idx_ - 1U];
                    if (!cat.save_path.empty()) {
                        save_dir_input_.SetText(PathText(cat.save_path));
                    } else {
                        save_dir_input_.SetText(PathText(default_save_dir_));
                    }
                }
                RefreshDiskSpace();
            }
            dropdown_.Close();
            return true;
        }
        dropdown_.Close();
        return true;
    }

    if (start_paused_box_.contains(x, y)) {
        start_paused_ = !start_paused_;
        return true;
    }
    if (after_download_btn_.contains(x, y)) {
        save_dir_input_.Blur();
        magnet_input_.Blur();
        dropdown_.id = 2;
        dropdown_.selected_index = static_cast<std::size_t>(completion_mode_);
        dropdown_.options = {"Use global", "Seed", "Pause on complete"};
        LayoutDropdownPopup(dropdown_,
                            UiRect{after_download_btn_.left(), after_download_btn_.top(),
                                   after_download_btn_.width(), after_download_btn_.height()},
                            win_w_, win_h_);
        return true;
    }
    if (auto_tmm_box_.contains(x, y)) {
        if (!auto_tmm_) {
            manual_save_dir_ = save_dir_input_.text;
        }
        auto_tmm_ = !auto_tmm_;
        if (auto_tmm_) {
            if (selected_category_idx_ > 0U && selected_category_idx_ - 1U < categories_.size() &&
                !categories_[selected_category_idx_ - 1U].save_path.empty()) {
                save_dir_input_.SetText(
                    PathText(categories_[selected_category_idx_ - 1U].save_path));
            } else {
                save_dir_input_.SetText(PathText(default_save_dir_));
            }
        } else {
            save_dir_input_.SetText(manual_save_dir_);
        }
        RefreshDiskSpace();
        return true;
    }

    if (mode_ == Mode::MagnetUri &&
        HandleTextInputMouseDown(magnet_input_, magnet_rect_, input_font_, x, y)) {
        save_dir_input_.Blur();
        return true;
    }
    if (HandleTextInputMouseDown(save_dir_input_, save_rect_, input_font_, x, y)) {
        magnet_input_.Blur();
        return true;
    }
    if (browse_btn_.contains(x, y)) {
        if (pick_folder) {
            if (auto chosen = pick_folder()) {
                save_dir_input_.SetText(PathText(*chosen));
                auto_tmm_ = false;
                RefreshDiskSpace();
            }
        }
        return true;
    }
    if (category_btn_.contains(x, y) && !categories_.empty()) {
        save_dir_input_.Blur();
        magnet_input_.Blur();
        dropdown_.id = 1;
        dropdown_.selected_index = selected_category_idx_;
        dropdown_.options.clear();
        dropdown_.options.emplace_back("None");
        for (const auto& cat : categories_) {
            dropdown_.options.push_back(cat.name);
        }
        LayoutDropdownPopup(dropdown_,
                            UiRect{category_btn_.left(), category_btn_.top(), category_btn_.width(),
                                   category_btn_.height()},
                            win_w_, win_h_, 24.0F, category_btn_.width());
        return true;
    }
    if (!file_tree_.VisibleRows().empty()) {
        if (select_all_btn_.contains(x, y)) {
            std::fill(selected_files_.begin(), selected_files_.end(), true);
            error_text_.clear();
            RebuildFileTree();
            return true;
        }
        if (select_none_btn_.contains(x, y)) {
            std::fill(selected_files_.begin(), selected_files_.end(), false);
            RebuildFileTree();
            return true;
        }
        if (file_list_rect_.contains(x, y)) {
            if (file_scroll_.BeginScrollbarDrag(
                    ScrollState::ScrollbarTrackRect(
                        UiRect{file_list_rect_.left(), file_list_rect_.top(),
                               file_list_rect_.width(), file_list_rect_.height()}),
                    x, y)) {
                return true;
            }
            constexpr float kRowH = 22.0F;
            const float rel_y = y - file_list_rect_.top() + file_scroll_.offset_y;
            const auto vis_idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
            const auto& tree_rows = file_tree_.VisibleRows();
            if (vis_idx < tree_rows.size()) {
                const auto& row = tree_rows[vis_idx];
                const float indent_x =
                    file_list_rect_.left() + 6.0F + static_cast<float>(row.depth) * 16.0F;
                if (row.is_folder) {
                    if (x < indent_x + 16.0F) {
                        file_tree_.ToggleExpand(row.node_id);
                    } else {
                        const bool next_sel = (row.check_state != TriState::Checked);
                        for (const std::size_t idx :
                             file_tree_.DescendantFileIndices(row.node_id)) {
                            if (idx < selected_files_.size()) {
                                selected_files_[idx] = next_sel;
                            }
                        }
                        error_text_.clear();
                        RebuildFileTree();
                    }
                } else if (row.file_index.has_value() && *row.file_index < selected_files_.size()) {
                    selected_files_[*row.file_index] = !selected_files_[*row.file_index];
                    error_text_.clear();
                    RebuildFileTree();
                }
            }
            return true;
        }
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        TrySubmit();
        return true;
    }
    magnet_input_.Blur();
    save_dir_input_.Blur();
    return true;
}

void AddTorrentDialog::TrySubmit() {
    AddTorrentSubmission sub;
    try {
        sub.save_dir =
            save_dir_input_.text.empty() ? default_save_dir_ : PathFromText(save_dir_input_.text);
    } catch (const std::filesystem::filesystem_error&) {
        error_text_ = "Invalid save folder path";
        return;
    }
    if (selected_category_idx_ > 0U && selected_category_idx_ <= categories_.size()) {
        sub.category = categories_[selected_category_idx_ - 1U].name;
    }
    sub.auto_tmm = auto_tmm_;
    sub.start_paused = start_paused_;
    sub.completion_mode = completion_mode_;
    if (mode_ == Mode::MagnetUri) {
        auto parsed = ParseMagnetUri(magnet_input_.text);
        if (!parsed) {
            error_text_ = "Invalid magnet URI";
            return;
        }
        sub.is_magnet = true;
        sub.magnet_uri = magnet_input_.text;
        if (HasResolvedMetadata()) {
            const bool any_selected = std::any_of(selected_files_.begin(), selected_files_.end(),
                                                  [](bool v) { return v; });
            if (!selected_files_.empty() && !any_selected) {
                error_text_ = "Select at least one file";
                return;
            }
            sub.resolved_meta = meta_;
            sub.priorities.reserve(selected_files_.size());
            for (bool sel : selected_files_) {
                sub.priorities.push_back(sel ? FilePriority::Normal : FilePriority::Skip);
            }
        }
    } else {
        const bool any_selected =
            std::any_of(selected_files_.begin(), selected_files_.end(), [](bool v) { return v; });
        if (!selected_files_.empty() && !any_selected) {
            error_text_ = "Select at least one file";
            return;
        }
        sub.is_magnet = false;
        sub.torrent_path = torrent_path_;
        sub.priorities.reserve(selected_files_.size());
        for (bool sel : selected_files_) {
            sub.priorities.push_back(sel ? FilePriority::Normal : FilePriority::Skip);
        }
    }
    submission_ = std::move(sub);
    Close();
}

bool AddTorrentDialog::OnMouseWheel(float delta_y) {
    if (!IsOpen()) {
        return false;
    }
    if (file_list_rect_.contains(mouse_x_, mouse_y_)) {
        file_scroll_.ScrollBy(-delta_y * 42.0F);
    }
    return true;
}

bool AddTorrentDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                                 const std::function<std::string()>& get_clipboard,
                                 const std::function<void(std::string_view)>& set_clipboard) {
    if (!IsOpen()) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        TrySubmit();
        return true;
    }
    if (vk == VK_TAB) {
        if (mode_ == Mode::MagnetUri) {
            std::array<TextInputState*, 2> fields{&magnet_input_, &save_dir_input_};
            CycleTextInputFocus(fields, shift);
        } else {
            save_dir_input_.Focus(true);
        }
        return true;
    }
    TextInputState* active = magnet_input_.focused
                                 ? &magnet_input_
                                 : (save_dir_input_.focused ? &save_dir_input_ : nullptr);
    if (active == nullptr) {
        return true;
    }
    bool modified = false;
    (void)HandleTextInputKey(*active, vk, ctrl, shift,
                             TextInputKeyCallbacks{get_clipboard, set_clipboard}, &modified);
    if (modified) {
        error_text_.clear();
        if (active == &save_dir_input_) {
            auto_tmm_ = false;
        }
    }
    RefreshDiskSpace();
    return true;
}

bool AddTorrentDialog::OnChar(std::uint32_t codepoint) {
    if (!IsOpen()) {
        return false;
    }
    if (magnet_input_.focused) {
        magnet_input_.InsertChar(codepoint);
        error_text_.clear();
    } else if (save_dir_input_.focused) {
        save_dir_input_.InsertChar(codepoint);
        auto_tmm_ = false;
        error_text_.clear();
        RefreshDiskSpace();
    }
    return true;
}

std::optional<AddTorrentSubmission> AddTorrentDialog::TakeSubmission() {
    auto out = std::move(submission_);
    submission_.reset();
    return out;
}

bool AddTorrentDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = auto_tmm_anim_.Step(dt_sec, animations_enabled);
    for (auto& anim : file_anims_) {
        active |= anim.Step(dt_sec, animations_enabled);
    }
    return active;
}

bool AddTorrentDialog::IsAnimating() const noexcept {
    if (auto_tmm_anim_.IsActive()) {
        return true;
    }
    for (const auto& anim : file_anims_) {
        if (anim.IsActive()) {
            return true;
        }
    }
    return false;
}

} // namespace harbour
