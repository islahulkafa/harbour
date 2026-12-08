#include "ui/dialogs/add_torrent_dialog.hpp"

#include "torrent/magnet_uri.hpp"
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

void AddTorrentDialog::OpenTorrent(std::filesystem::path torrent_path, TorrentMeta meta,
                                   std::filesystem::path default_save_dir,
                                   std::vector<CategoryConfig> categories) {
    mode_ = Mode::TorrentFile;
    torrent_path_ = std::move(torrent_path);
    meta_ = std::move(meta);
    categories_ = std::move(categories);
    selected_category_idx_ = 0U;
    default_save_dir_ = default_save_dir;
    selected_files_.assign(meta_.files.size(), true);
    file_anims_.assign(meta_.files.size(), AnimatedFloat{});
    for (auto& anim : file_anims_) {
        anim.Snap(1.0F);
    }
    save_dir_input_.SetText(default_save_dir.string());
    save_dir_input_.placeholder = "Download folder path";
    save_dir_input_.Blur();
    magnet_input_.SetText({});
    magnet_input_.Blur();
    file_scroll_ = {};
    error_text_.clear();
    submission_.reset();
}

void AddTorrentDialog::OpenMagnet(std::filesystem::path default_save_dir, std::string initial_text,
                                  std::vector<CategoryConfig> categories) {
    mode_ = Mode::MagnetUri;
    torrent_path_.clear();
    meta_ = {};
    categories_ = std::move(categories);
    selected_category_idx_ = 0U;
    default_save_dir_ = default_save_dir;
    selected_files_.clear();
    save_dir_input_.SetText(default_save_dir.string());
    save_dir_input_.placeholder = "Download folder path";
    save_dir_input_.Blur();
    magnet_input_.SetText(std::move(initial_text));
    magnet_input_.placeholder = "Paste magnet:?xt=urn:btih:... URI";
    magnet_input_.Focus(true);
    error_text_.clear();
    submission_.reset();
}

void AddTorrentDialog::Close() noexcept {
    mode_ = Mode::Hidden;
    error_text_.clear();
}

void AddTorrentDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const SkFont& body_font,
                            const ThemePalette& palette, bool cursor_visible) {
    if (!IsOpen() || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect content = SkRect::MakeLTRB(20.0F, 20.0F, std::max(40.0F, win_w - 20.0F),
                                            std::max(40.0F, win_h - 20.0F));

    const float footer_h = 32.0F;
    const float btn_w = 96.0F;
    ok_btn_ =
        SkRect::MakeXYWH(content.right() - btn_w, content.bottom() - footer_h, btn_w, footer_h);
    cancel_btn_ = SkRect::MakeXYWH(ok_btn_.left() - btn_w - 8.0F, content.bottom() - footer_h,
                                   btn_w, footer_h);

    const float body_bottom = ok_btn_.top() - 20.0F;
    const float left_w = std::clamp(content.width() * 0.42F, 260.0F, 360.0F);
    const SkRect left_pane =
        SkRect::MakeLTRB(content.left(), content.top(), content.left() + left_w, body_bottom);
    const SkRect right_pane =
        SkRect::MakeLTRB(left_pane.right() + 16.0F, content.top(), content.right(), body_bottom);

    std::vector<std::size_t> visible_files;
    if (mode_ == Mode::TorrentFile) {
        visible_files.reserve(meta_.files.size());
        for (std::size_t i = 0; i < meta_.files.size(); ++i) {
            if (!meta_.files[i].is_pad) {
                visible_files.push_back(i);
            }
        }
    }

    // Left column: source, save path, category, summary
    float ly = left_pane.top();
    if (mode_ == Mode::TorrentFile) {
        magnet_rect_ = SkRect::MakeEmpty();
        const float info_h = 84.0F;
        const SkRect info_box = SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width(), info_h);
        DrawGroupBox(canvas, info_box, "Torrent Information", body_font, palette);
        DrawTextBox(canvas, meta_.name, body_font, palette.text_primary,
                    SkRect::MakeXYWH(info_box.left() + 10.0F, info_box.top() + 20.0F,
                                     info_box.width() - 20.0F, 20.0F),
                    TextAlign::Left, true);
        DrawTextBox(canvas, "Size: " + FormatBytes(meta_.PayloadTotalBytes()), body_font,
                    palette.text_secondary,
                    SkRect::MakeXYWH(info_box.left() + 10.0F, info_box.top() + 42.0F,
                                     info_box.width() - 20.0F, 18.0F),
                    TextAlign::Left, true);
        DrawTextBox(canvas, "Files: " + std::to_string(visible_files.size()), body_font,
                    palette.text_secondary,
                    SkRect::MakeXYWH(info_box.left() + 10.0F, info_box.top() + 60.0F,
                                     info_box.width() - 20.0F, 18.0F),
                    TextAlign::Left, true);
        ly += info_h + 14.0F;
    } else {
        DrawTextBox(canvas, "Magnet URI", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width(), 16.0F),
                    TextAlign::Left, false);
        ly += 20.0F;
        magnet_rect_ = SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width(), 32.0F);
        DrawSearchInput(canvas, magnet_rect_, magnet_input_, body_font, palette, cursor_visible);
        ly += 40.0F;

        if (!magnet_input_.text.empty()) {
            if (auto parsed = ParseMagnetUri(magnet_input_.text); parsed.has_value()) {
                const std::string dn =
                    parsed->display_name.empty() ? ToHex(parsed->info_hash) : parsed->display_name;
                DrawTextBox(canvas, "Name: " + dn, body_font, palette.text_secondary,
                            SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width(), 18.0F),
                            TextAlign::Left, true);
                ly += 22.0F;
            }
        }
    }

    DrawTextBox(canvas, "Save at", body_font, palette.text_secondary,
                SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width(), 16.0F), TextAlign::Left,
                false);
    ly += 20.0F;

    const float browse_w = 80.0F;
    save_rect_ = SkRect::MakeXYWH(left_pane.left(), ly, left_pane.width() - browse_w - 8.0F, 32.0F);
    browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 8.0F, ly, browse_w, 32.0F);
    DrawSearchInput(canvas, save_rect_, save_dir_input_, body_font, palette, cursor_visible);
    DrawToolbarButton(canvas, browse_btn_, "Browse", body_font, palette,
                      browse_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    ly += 42.0F;

    if (!categories_.empty()) {
        const std::string cat_label = selected_category_idx_ == 0U
                                          ? std::string("None")
                                          : categories_[selected_category_idx_ - 1U].name;
        DrawTextBox(canvas, "Category", body_font, palette.text_secondary,
                    SkRect::MakeXYWH(left_pane.left(), ly, 90.0F, 30.0F), TextAlign::Left, false);
        category_btn_ = SkRect::MakeXYWH(left_pane.left() + 94.0F, ly,
                                         std::max(120.0F, left_pane.width() - 94.0F), 30.0F);
        DrawDropdownTrigger(canvas, category_btn_, cat_label, body_font, palette,
                            category_btn_.contains(mouse_x_, mouse_y_), dropdown_.open, true);
        ly += 38.0F;
    } else {
        category_btn_ = SkRect::MakeEmpty();
    }

    if (!error_text_.empty()) {
        DrawTextBox(canvas, error_text_, body_font, palette.status_error,
                    SkRect::MakeLTRB(left_pane.left(), ly + 4.0F, left_pane.right(), body_bottom),
                    TextAlign::Left, true);
    }

    // Right column: file list / content
    float ry = right_pane.top();
    DrawTextBox(canvas, "Content", body_font, palette.text_secondary,
                SkRect::MakeXYWH(right_pane.left(), ry, 100.0F, 28.0F), TextAlign::Left, false);
    if (mode_ == Mode::TorrentFile) {
        select_none_btn_ = SkRect::MakeXYWH(right_pane.right() - 96.0F, ry, 96.0F, 28.0F);
        select_all_btn_ = SkRect::MakeXYWH(select_none_btn_.left() - 96.0F, ry, 88.0F, 28.0F);
        DrawToolbarButton(canvas, select_all_btn_, "Select All", body_font, palette,
                          select_all_btn_.contains(mouse_x_, mouse_y_), false, true);
        DrawToolbarButton(canvas, select_none_btn_, "Select None", body_font, palette,
                          select_none_btn_.contains(mouse_x_, mouse_y_), false, true);
    } else {
        select_all_btn_ = SkRect::MakeEmpty();
        select_none_btn_ = SkRect::MakeEmpty();
    }
    ry += 34.0F;

    file_list_rect_ = SkRect::MakeLTRB(right_pane.left(), ry, right_pane.right(), body_bottom);
    const SkRRect list_frame = SkRRect::MakeRectXY(file_list_rect_, 2.0F, 2.0F);
    SkPaint list_bg;
    list_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(list_frame, list_bg);
    SkPaint list_border;
    list_border.setAntiAlias(true);
    list_border.setStyle(SkPaint::kStroke_Style);
    list_border.setStrokeWidth(1.0F);
    list_border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(list_frame, list_border);

    if (mode_ == Mode::TorrentFile) {
        constexpr float kRowH = 26.0F;
        file_scroll_.SetBounds(static_cast<float>(visible_files.size()) * kRowH,
                               file_list_rect_.height());
        const auto vis = ComputeVisibleRows(visible_files.size(), kRowH, file_scroll_.offset_y,
                                            file_list_rect_.height());

        canvas->save();
        canvas->clipRRect(list_frame, true);
        if (visible_files.empty()) {
            DrawTextBox(canvas, "No files in torrent metadata", body_font, palette.text_muted,
                        file_list_rect_, TextAlign::Center, true);
        }
        for (std::size_t v = vis.first; v < vis.last_exclusive; ++v) {
            const std::size_t idx = visible_files[v];
            const float row_y =
                file_list_rect_.top() + static_cast<float>(v) * kRowH - file_scroll_.offset_y;
            const SkRect row = SkRect::MakeXYWH(file_list_rect_.left() + 8.0F, row_y,
                                                file_list_rect_.width() - 16.0F, kRowH);
            const std::string label = meta_.files[idx].relative_path.generic_string() + "  (" +
                                      FormatBytes(meta_.files[idx].length) + ")";
            if (idx < file_anims_.size()) {
                file_anims_[idx].SetTarget(selected_files_[idx] ? 1.0F : 0.0F);
            }
            const float ct = idx < file_anims_.size() ? file_anims_[idx].current
                                                      : (selected_files_[idx] ? 1.0F : 0.0F);
            DrawCheckbox(canvas, row, selected_files_[idx], label, body_font, palette, ct);
        }
        canvas->restore();
    } else {
        DrawTextBox(canvas, "Waiting for metadata... Files will appear after download starts",
                    body_font, palette.text_muted, file_list_rect_.makeInset(12.0F, 0.0F),
                    TextAlign::Center, true);
    }

    DrawDialogFooter(canvas, content, ok_btn_.top() - 12.0F, palette);

    DrawToolbarButton(canvas, cancel_btn_, "Cancel", body_font, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    DrawToolbarButton(canvas, ok_btn_, mode_ == Mode::TorrentFile ? "Start" : "Add", body_font,
                      palette, ok_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    if (dropdown_.open) {
        DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, body_font, palette);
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
        (!categories_.empty() && category_btn_.contains(x, y)) ||
        (mode_ == Mode::TorrentFile &&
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
        if (category_btn_.contains(x, y)) {
            dropdown_.Close();
            return true;
        }
        if (const auto hit = dropdown_.HitTestItem(x, y)) {
            selected_category_idx_ = *hit;
            if (selected_category_idx_ == 0U) {
                save_dir_input_.SetText(default_save_dir_.string());
            } else if (selected_category_idx_ - 1U < categories_.size()) {
                const auto& cat = categories_[selected_category_idx_ - 1U];
                if (!cat.save_path.empty()) {
                    save_dir_input_.SetText(cat.save_path.string());
                } else {
                    save_dir_input_.SetText(default_save_dir_.string());
                }
            }
            dropdown_.Close();
            return true;
        }
        dropdown_.Close();
        return true;
    }

    if (mode_ == Mode::MagnetUri && magnet_rect_.contains(x, y)) {
        magnet_input_.Focus();
        save_dir_input_.Blur();
        return true;
    }
    if (save_rect_.contains(x, y)) {
        save_dir_input_.Focus();
        magnet_input_.Blur();
        return true;
    }
    if (browse_btn_.contains(x, y)) {
        if (pick_folder) {
            if (auto chosen = pick_folder()) {
                save_dir_input_.SetText(chosen->string());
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
    if (mode_ == Mode::TorrentFile) {
        if (select_all_btn_.contains(x, y)) {
            std::fill(selected_files_.begin(), selected_files_.end(), true);
            error_text_.clear();
            return true;
        }
        if (select_none_btn_.contains(x, y)) {
            std::fill(selected_files_.begin(), selected_files_.end(), false);
            return true;
        }
        if (file_list_rect_.contains(x, y)) {
            constexpr float kRowH = 26.0F;
            const float rel_y = y - file_list_rect_.top() + file_scroll_.offset_y;
            const auto vis_idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
            std::size_t cur = 0;
            for (std::size_t i = 0; i < selected_files_.size(); ++i) {
                if (i < meta_.files.size() && meta_.files[i].is_pad) {
                    continue;
                }
                if (cur == vis_idx) {
                    selected_files_[i] = !selected_files_[i];
                    error_text_.clear();
                    break;
                }
                ++cur;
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
    return true;
}

void AddTorrentDialog::TrySubmit() {
    AddTorrentSubmission sub;
    sub.save_dir = save_dir_input_.text.empty() ? std::filesystem::path("downloads")
                                                : std::filesystem::path(save_dir_input_.text);
    if (selected_category_idx_ > 0U && selected_category_idx_ <= categories_.size()) {
        sub.category = categories_[selected_category_idx_ - 1U].name;
    }
    if (mode_ == Mode::MagnetUri) {
        auto parsed = ParseMagnetUri(magnet_input_.text);
        if (!parsed) {
            error_text_ = "Invalid magnet URI";
            return;
        }
        sub.is_magnet = true;
        sub.magnet_uri = magnet_input_.text;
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
    if (mode_ == Mode::TorrentFile && file_list_rect_.contains(mouse_x_, mouse_y_)) {
        file_scroll_.ScrollBy(-delta_y * 42.0F);
    }
    return true;
}

bool AddTorrentDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                                 const std::function<std::string()>& get_clipboard) {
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
            if (magnet_input_.focused) {
                magnet_input_.Blur();
                save_dir_input_.Focus(true);
            } else {
                save_dir_input_.Blur();
                magnet_input_.Focus(true);
            }
        } else {
            if (save_dir_input_.focused) {
                save_dir_input_.Blur();
            } else {
                save_dir_input_.Focus(true);
            }
        }
        return true;
    }
    TextInputState* active = magnet_input_.focused
                                 ? &magnet_input_
                                 : (save_dir_input_.focused ? &save_dir_input_ : nullptr);
    if (active == nullptr) {
        return true;
    }
    if (ctrl && vk == 'V' && get_clipboard) {
        active->InsertText(get_clipboard());
    } else if (ctrl && vk == 'A') {
        active->SelectAll();
    } else if (vk == VK_BACK) {
        active->Backspace();
    } else if (vk == VK_DELETE) {
        active->DeleteForward();
    } else if (vk == VK_LEFT) {
        active->MoveLeft(shift);
    } else if (vk == VK_RIGHT) {
        active->MoveRight(shift);
    } else if (vk == VK_HOME) {
        active->MoveHome(shift);
    } else if (vk == VK_END) {
        active->MoveEnd(shift);
    }
    return true;
}

bool AddTorrentDialog::OnChar(std::uint32_t codepoint) {
    if (!IsOpen()) {
        return false;
    }
    if (magnet_input_.focused) {
        magnet_input_.InsertChar(codepoint);
    } else if (save_dir_input_.focused) {
        save_dir_input_.InsertChar(codepoint);
    }
    return true;
}

std::optional<AddTorrentSubmission> AddTorrentDialog::TakeSubmission() {
    auto out = std::move(submission_);
    submission_.reset();
    return out;
}

bool AddTorrentDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = false;
    for (auto& anim : file_anims_) {
        active |= anim.Step(dt_sec, animations_enabled);
    }
    return active;
}

bool AddTorrentDialog::IsAnimating() const noexcept {
    for (const auto& anim : file_anims_) {
        if (anim.IsActive()) {
            return true;
        }
    }
    return false;
}

} // namespace harbour
