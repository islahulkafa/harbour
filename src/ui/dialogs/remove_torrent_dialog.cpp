#include "ui/dialogs/remove_torrent_dialog.hpp"

#include "include/core/SkRRect.h"
#include "ui/widgets/widgets.hpp"

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

void RemoveTorrentDialog::Open(std::vector<TorrentId> ids, std::string summary_name,
                               bool default_delete_files) {
    ids_ = std::move(ids);
    delete_files_ = default_delete_files;
    focus_idx_ = default_delete_files ? 1 : 2;
    check_anim_.Snap(delete_files_ ? 1.0F : 0.0F);
    decision_.reset();
    if (ids_.size() <= 1U) {
        prompt_text_ = "Remove \"" + summary_name + "\" from Harbour?";
    } else {
        prompt_text_ = "Remove " + std::to_string(ids_.size()) + " selected torrents from Harbour?";
    }
    open_ = !ids_.empty();
}

void RemoveTorrentDialog::Close() noexcept { open_ = false; }

void RemoveTorrentDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                               const ThemePalette& palette) {
    if (!open_ || canvas == nullptr) {
        return;
    }

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    const float icon_sz = 32.0F;
    const SkRect icon_tile = SkRect::MakeXYWH(body.left() + 4.0F, body.top() + 8.0F, 40.0F, 40.0F);
    SkPaint tile_bg;
    tile_bg.setAntiAlias(true);
    const ColorRgba badge_color = delete_files_ ? palette.status_error : palette.status_warning;
    tile_bg.setColor(ToSkColor(badge_color, 34));
    canvas->drawRRect(SkRRect::MakeRectXY(icon_tile, 4.0F, 4.0F), tile_bg);
    DrawIcon(canvas, IconId::AlertTriangle,
             SkRect::MakeXYWH(icon_tile.centerX() - icon_sz * 0.5F + 4.0F,
                              icon_tile.centerY() - icon_sz * 0.5F + 4.0F, 24.0F, 24.0F),
             badge_color, 1.8F);

    const float text_x = icon_tile.right() + 14.0F;
    const float text_w = std::max(80.0F, body.right() - text_x);
    DrawTextBox(canvas, prompt_text_, fonts.header, palette.text_primary,
                SkRect::MakeXYWH(text_x, body.top() + 6.0F, text_w, 22.0F), TextAlign::Left, true);

    const std::string_view sub_msg =
        delete_files_ ? "Selected files on disk will be permanently deleted."
                      : "Torrents will be removed from Harbour; files stay on disk.";
    DrawTextBox(canvas, sub_msg, fonts.small,
                delete_files_ ? palette.status_error : palette.text_secondary,
                SkRect::MakeXYWH(text_x, body.top() + 30.0F, text_w, 18.0F), TextAlign::Left, true);

    checkbox_rect_ = SkRect::MakeXYWH(text_x, body.top() + 58.0F, text_w, 24.0F);
    check_anim_.SetTarget(delete_files_ ? 1.0F : 0.0F);
    DrawCheckbox(canvas, checkbox_rect_, delete_files_, "Also delete downloaded files on disk",
                 fonts.body, palette, check_anim_.current);

    const auto [cancel_r, remove_r] = ComputeDialogFooterButtons(win_w, win_h, 92.0F, 88.0F);
    cancel_btn_ = ToSkRect(cancel_r);
    remove_btn_ = ToSkRect(remove_r);
    DrawClassicDialogFooter(canvas, win_w, win_h, palette);

    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts.body, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    DrawToolbarButton(canvas, remove_btn_, "Remove", fonts.body, palette,
                      remove_btn_.contains(mouse_x_, mouse_y_), false, true, false, true);

    const SkRect focus_target =
        focus_idx_ == 0 ? checkbox_rect_ : (focus_idx_ == 1 ? cancel_btn_ : remove_btn_);
    SkRect fr = focus_target;
    fr.outset(2.0F, 2.0F);
    SkPaint fp;
    fp.setAntiAlias(true);
    fp.setStyle(SkPaint::kStroke_Style);
    fp.setStrokeWidth(1.5F);
    fp.setColor(ToSkColor(palette.accent_primary));
    canvas->drawRRect(SkRRect::MakeRectXY(fr, 3.0F, 3.0F), fp);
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
    if (vk == VK_TAB) {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        focus_idx_ = (focus_idx_ + (shift ? 2 : 1)) % 3;
        return true;
    }
    if (vk == VK_LEFT || vk == VK_RIGHT) {
        focus_idx_ = (focus_idx_ == 1) ? 2 : 1;
        return true;
    }
    if (vk == VK_SPACE) {
        if (focus_idx_ == 0) {
            delete_files_ = !delete_files_;
        } else if (focus_idx_ == 1) {
            Close();
        } else {
            Confirm();
        }
        return true;
    }
    if (vk == VK_RETURN) {
        if (focus_idx_ == 1) {
            Close();
        } else {
            Confirm();
        }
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

bool RemoveTorrentDialog::IsAnimating() const noexcept { return check_anim_.IsActive(); }

} // namespace harbour
