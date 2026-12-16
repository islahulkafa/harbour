#include "ui/dialogs/label_dialog.hpp"

#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

void LabelDialog::OpenCategory(std::filesystem::path default_save_dir) {
    mode_ = LabelDialogMode::Category;
    is_category_ = true;
    target_torrent_id_ = 0U;
    target_file_index_.reset();
    name_input_.SetText({});
    name_input_.placeholder = "Category name (e.g. Movies)";
    name_input_.Focus(true);
    path_input_.SetText(default_save_dir.string());
    path_input_.placeholder = "Optional save folder (leave blank for default)";
    path_input_.Blur();
    error_text_.clear();
    result_.reset();
    open_ = true;
}

void LabelDialog::OpenTag() {
    mode_ = LabelDialogMode::Tag;
    is_category_ = false;
    target_torrent_id_ = 0U;
    target_file_index_.reset();
    name_input_.SetText({});
    name_input_.placeholder = "Tag name (e.g. Linux)";
    name_input_.Focus(true);
    path_input_.SetText({});
    path_input_.Blur();
    error_text_.clear();
    result_.reset();
    open_ = true;
}

void LabelDialog::OpenRename(std::string initial_name, std::uint32_t torrent_id,
                             std::optional<std::size_t> file_index) {
    mode_ = file_index.has_value() ? LabelDialogMode::RenameFile : LabelDialogMode::RenameTorrent;
    is_category_ = false;
    target_torrent_id_ = torrent_id;
    target_file_index_ = file_index;
    name_input_.SetText(std::move(initial_name));
    name_input_.placeholder =
        file_index.has_value() ? "New relative file path" : "New torrent display name";
    name_input_.Focus(true);
    path_input_.SetText({});
    path_input_.Blur();
    error_text_.clear();
    result_.reset();
    open_ = true;
}

void LabelDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                       const ThemePalette& palette, bool cursor_visible) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    std::string_view group_title = "Tag Details";
    std::string_view prompt_label = "Tag name";
    if (mode_ == LabelDialogMode::Category) {
        group_title = "Category Details";
        prompt_label = "Category name";
    } else if (mode_ == LabelDialogMode::RenameTorrent) {
        group_title = "Rename Torrent";
        prompt_label = "Torrent name";
    } else if (mode_ == LabelDialogMode::RenameFile) {
        group_title = "Rename File";
        prompt_label = "File path";
    }

    input_font_ = fonts.body;
    DrawGroupBox(canvas, body, group_title, fonts.body, palette);
    const float inner_x = body.left() + DialogMetrics::kGroupPad;
    const float inner_w = std::max(40.0F, body.width() - 2.0F * DialogMetrics::kGroupPad);
    float y = body.top() + DialogMetrics::kGroupTopOffset;

    DrawTextBox(canvas, prompt_label, fonts.small, palette.text_secondary,
                SkRect::MakeXYWH(inner_x, y, inner_w, 16.0F));
    y += 18.0F;
    name_rect_ = SkRect::MakeXYWH(inner_x, y, inner_w, DialogMetrics::kInputH);
    DrawSearchInput(canvas, name_rect_, name_input_, fonts.body, palette, cursor_visible);
    y += DialogMetrics::kInputH + 8.0F;

    if (is_category_) {
        DrawTextBox(canvas, "Save folder (optional)", fonts.small, palette.text_secondary,
                    SkRect::MakeXYWH(inner_x, y, inner_w, 16.0F));
        y += 18.0F;
        path_rect_ = SkRect::MakeXYWH(inner_x, y, inner_w - 86.0F, DialogMetrics::kInputH);
        browse_btn_ = SkRect::MakeXYWH(path_rect_.right() + 6.0F, y, 80.0F, DialogMetrics::kInputH);
        DrawSearchInput(canvas, path_rect_, path_input_, fonts.body, palette, cursor_visible);
        DrawToolbarButton(canvas, browse_btn_, "Browse", fonts.body, palette,
                          browse_btn_.contains(mouse_x_, mouse_y_), false, true);
    } else {
        path_rect_ = SkRect::MakeEmpty();
        browse_btn_ = SkRect::MakeEmpty();
    }

    const auto [cancel_r, ok_r] = ComputeDialogFooterButtons(win_w, win_h, 92.0F, 88.0F);
    cancel_btn_ = ToSkRect(cancel_r);
    ok_btn_ = ToSkRect(ok_r);
    DrawClassicDialogFooter(canvas, win_w, win_h, palette, error_text_, &fonts.small,
                            cancel_btn_.left() - 8.0F);

    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts.body, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true);
    DrawToolbarButton(
        canvas, ok_btn_,
        (mode_ == LabelDialogMode::RenameTorrent || mode_ == LabelDialogMode::RenameFile) ? "Rename"
                                                                                          : "Add",
        fonts.body, palette, ok_btn_.contains(mouse_x_, mouse_y_), false, true, true);
}

bool LabelDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    if (name_input_.mouse_selecting) {
        (void)HandleTextInputMouseMove(name_input_, name_rect_, input_font_, x);
    } else if (is_category_ && path_input_.mouse_selecting) {
        (void)HandleTextInputMouseMove(path_input_, path_rect_, input_font_, x);
    }
    return true;
}

CursorShape LabelDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (name_rect_.contains(x, y) || (is_category_ && path_rect_.contains(x, y))) {
        return CursorShape::IBeam;
    }
    if (ok_btn_.contains(x, y) || cancel_btn_.contains(x, y) ||
        (is_category_ && browse_btn_.contains(x, y))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool LabelDialog::OnMouseDown(
    float x, float y, const std::function<std::optional<std::filesystem::path>()>& pick_folder) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (HandleTextInputMouseDown(name_input_, name_rect_, input_font_, x, y)) {
        path_input_.Blur();
        return true;
    }
    if (is_category_ && HandleTextInputMouseDown(path_input_, path_rect_, input_font_, x, y)) {
        name_input_.Blur();
        return true;
    }
    if (is_category_ && browse_btn_.contains(x, y) && pick_folder) {
        if (auto dir = pick_folder()) {
            path_input_.SetText(dir->string());
        }
        return true;
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        TrySubmit();
        return true;
    }
    name_input_.Blur();
    path_input_.Blur();
    return true;
}

void LabelDialog::TrySubmit() {
    std::string trimmed = name_input_.text;
    while (!trimmed.empty() && trimmed.front() == ' ') {
        trimmed.erase(trimmed.begin());
    }
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.pop_back();
    }
    if (trimmed.empty()) {
        error_text_ = "Name cannot be empty";
        return;
    }
    LabelSubmission sub;
    sub.mode = mode_;
    sub.name = std::move(trimmed);
    sub.torrent_id = target_torrent_id_;
    sub.file_index = target_file_index_;
    if (is_category_ && !path_input_.text.empty()) {
        sub.save_path = std::filesystem::path(path_input_.text);
    }
    result_ = std::move(sub);
    Close();
}

bool LabelDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                            const std::function<std::string()>& get_clipboard,
                            const std::function<void(std::string_view)>& set_clipboard) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        TrySubmit();
        return true;
    }
    if (vk == VK_TAB && is_category_) {
        std::array<TextInputState*, 2> fields{&name_input_, &path_input_};
        CycleTextInputFocus(fields, shift);
        return true;
    }
    TextInputState* active =
        name_input_.focused ? &name_input_ : (path_input_.focused ? &path_input_ : nullptr);
    if (active == nullptr) {
        return true;
    }
    bool modified = false;
    (void)HandleTextInputKey(*active, vk, ctrl, shift,
                             TextInputKeyCallbacks{get_clipboard, set_clipboard}, &modified);
    if (modified) {
        error_text_.clear();
    }
    return true;
}

bool LabelDialog::OnChar(std::uint32_t codepoint) {
    if (!open_) {
        return false;
    }
    if (name_input_.focused) {
        name_input_.InsertChar(codepoint);
        error_text_.clear();
    } else if (path_input_.focused) {
        path_input_.InsertChar(codepoint);
        error_text_.clear();
    }
    return true;
}

std::optional<LabelSubmission> LabelDialog::TakeSubmission() {
    auto out = std::move(result_);
    result_.reset();
    return out;
}

} // namespace harbour
