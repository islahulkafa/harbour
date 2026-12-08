#include "ui/remove_torrent_dialog.hpp"

#include "ui/widgets.hpp"

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

void RemoveTorrentDialog::Open(
    std::vector<TorrentId> ids,
    std::string summary_name,
    bool default_delete_files
) {
    ids_ = std::move(ids);
    delete_files_ = default_delete_files;
    check_anim_.Snap(delete_files_ ? 1.0F : 0.0F);
    decision_.reset();
    if (ids_.size() <= 1U) {
        prompt_text_ = "Remove \"" + summary_name + "\" from Harbour?";
    } else {
        prompt_text_ =
            "Remove " + std::to_string(ids_.size()) + " selected torrents from Harbour?";
    }
    open_ = !ids_.empty();
}

void RemoveTorrentDialog::Close() noexcept {
    open_ = false;
}

void RemoveTorrentDialog::Draw(
    SkCanvas* canvas,
    float win_w,
    float win_h,
    const SkFont& body_font,
    const ThemePalette& palette
) {
    if (!open_ || canvas == nullptr) {
        return;
    }

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect content = SkRect::MakeLTRB(
        20.0F, 20.0F, std::max(40.0F, win_w - 20.0F), std::max(40.0F, win_h - 20.0F)
    );

    DrawTextBox(
        canvas,
        prompt_text_,
        body_font,
        palette.text_primary,
        SkRect::MakeXYWH(content.left(), content.top(), content.width(), 22.0F),
        TextAlign::Left,
        true
    );

    checkbox_rect_ =
        SkRect::MakeXYWH(content.left(), content.top() + 34.0F, content.width(), 24.0F);
    check_anim_.SetTarget(delete_files_ ? 1.0F : 0.0F);
    DrawCheckbox(
        canvas,
        checkbox_rect_,
        delete_files_,
        "Also delete downloaded files on disk",
        body_font,
        palette,
        check_anim_.current
    );

    const float footer_h = 32.0F;
    const float btn_w = 96.0F;
    remove_btn_ =
        SkRect::MakeXYWH(content.right() - btn_w, content.bottom() - footer_h, btn_w, footer_h);
    cancel_btn_ = SkRect::MakeXYWH(
        remove_btn_.left() - btn_w - 8.0F, content.bottom() - footer_h, btn_w, footer_h
    );

    DrawDialogFooter(canvas, content, remove_btn_.top() - 12.0F, palette);

    DrawToolbarButton(
        canvas,
        cancel_btn_,
        "Cancel",
        body_font,
        palette,
        cancel_btn_.contains(mouse_x_, mouse_y_),
        false,
        true,
        false
    );
    DrawToolbarButton(
        canvas,
        remove_btn_,
        "Remove",
        body_font,
        palette,
        remove_btn_.contains(mouse_x_, mouse_y_),
        false,
        true,
        false,
        true
    );
}

bool RemoveTorrentDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    return true;
}

CursorShape RemoveTorrentDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (checkbox_rect_.contains(x, y) || cancel_btn_.contains(x, y) || remove_btn_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool RemoveTorrentDialog::OnMouseDown(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    if (checkbox_rect_.contains(x, y)) {
        delete_files_ = !delete_files_;
        return true;
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (remove_btn_.contains(x, y)) {
        Confirm();
        return true;
    }
    return true;
}

bool RemoveTorrentDialog::OnKeyDown(std::uint32_t vk) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_SPACE) {
        delete_files_ = !delete_files_;
        return true;
    }
    if (vk == VK_RETURN) {
        Confirm();
        return true;
    }
    return false;
}

void RemoveTorrentDialog::Confirm() {
    decision_ = RemoveTorrentDecision{ids_, delete_files_};
    open_ = false;
}

std::optional<RemoveTorrentDecision> RemoveTorrentDialog::TakeDecision() {
    auto out = std::move(decision_);
    decision_.reset();
    return out;
}

bool RemoveTorrentDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    return check_anim_.Step(dt_sec, animations_enabled);
}

bool RemoveTorrentDialog::IsAnimating() const noexcept {
    return check_anim_.IsActive();
}

} // namespace harbour
