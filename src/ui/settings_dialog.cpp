#include "ui/settings_dialog.hpp"

#include "ui/widgets.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

[[nodiscard]] std::uint64_t ParseUintOr(std::string_view text, std::uint64_t fallback) noexcept {
    if (text.empty()) {
        return fallback;
    }
    std::uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    return (ec == std::errc() && ptr == text.data() + text.size()) ? val : fallback;
}

[[nodiscard]] std::string_view EncryptionLabel(EncryptionPolicy policy) noexcept {
    switch (policy) {
    case EncryptionPolicy::Disable:
        return "Encryption: Disabled";
    case EncryptionPolicy::Prefer:
        return "Encryption: Prefer";
    case EncryptionPolicy::Require:
        return "Encryption: Require";
    }
    return "Encryption: Prefer";
}

} // namespace

void SettingsDialog::Open(const SessionSettings& current) {
    draft_ = current;
    save_dir_input_.SetText(current.download_dir.string());
    save_dir_input_.placeholder = "Default save folder";
    save_dir_input_.Blur();

    port_input_.SetText(std::to_string(current.listen_port));
    port_input_.placeholder = "51413";
    port_input_.Blur();

    dl_limit_input_.SetText(std::to_string(current.download_limit_bps / 1024ULL));
    dl_limit_input_.placeholder = "0";
    dl_limit_input_.Blur();

    ul_limit_input_.SetText(std::to_string(current.upload_limit_bps / 1024ULL));
    ul_limit_input_.placeholder = "0";
    ul_limit_input_.Blur();

    result_.reset();
    theme_anim_.Snap(draft_.dark_theme ? 1.0F : 0.0F);
    dht_anim_.Snap(draft_.enable_dht ? 1.0F : 0.0F);
    pex_anim_.Snap(draft_.enable_pex ? 1.0F : 0.0F);
    lsd_anim_.Snap(draft_.enable_lsd ? 1.0F : 0.0F);
    upnp_anim_.Snap(draft_.enable_port_mapping ? 1.0F : 0.0F);
    open_ = true;
}

void SettingsDialog::Draw(
    SkCanvas* canvas,
    float win_w,
    float win_h,
    const SkFont& body_font,
    const ThemePalette& palette,
    bool cursor_visible
) {
    if (!open_ || canvas == nullptr) {
        return;
    }

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect content =
        SkRect::MakeLTRB(20.0F, 20.0F, std::max(40.0F, win_w - 20.0F), std::max(40.0F, win_h - 20.0F));

    float y = content.top();
    DrawTextBox(
        canvas,
        "Download folder",
        body_font,
        palette.text_secondary,
        SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F),
        TextAlign::Left,
        false
    );
    y += 20.0F;
    save_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
    browse_btn_ = SkRect::MakeXYWH(save_rect_.right() + 8.0F, y, 88.0F, 32.0F);
    DrawSearchInput(canvas, save_rect_, save_dir_input_, body_font, palette, cursor_visible);
    DrawToolbarButton(
        canvas,
        browse_btn_,
        "Browse",
        body_font,
        palette,
        browse_btn_.contains(mouse_x_, mouse_y_),
        false,
        true
    );
    y += 40.0F;

    const float col_w = (content.width() - 16.0F) / 3.0F;
    DrawTextBox(
        canvas,
        "Listen port",
        body_font,
        palette.text_secondary,
        SkRect::MakeXYWH(content.left(), y, col_w, 16.0F)
    );
    DrawTextBox(
        canvas,
        "Max down (KiB/s)",
        body_font,
        palette.text_secondary,
        SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 16.0F)
    );
    DrawTextBox(
        canvas,
        "Max up (KiB/s)",
        body_font,
        palette.text_secondary,
        SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 16.0F)
    );
    y += 20.0F;

    port_rect_ = SkRect::MakeXYWH(content.left(), y, col_w, 32.0F);
    dl_rect_ = SkRect::MakeXYWH(content.left() + col_w + 8.0F, y, col_w, 32.0F);
    ul_rect_ = SkRect::MakeXYWH(content.left() + 2.0F * (col_w + 8.0F), y, col_w, 32.0F);
    DrawSearchInput(canvas, port_rect_, port_input_, body_font, palette, cursor_visible);
    DrawSearchInput(canvas, dl_rect_, dl_limit_input_, body_font, palette, cursor_visible);
    DrawSearchInput(canvas, ul_rect_, ul_limit_input_, body_font, palette, cursor_visible);
    y += 44.0F;

    enc_btn_ = SkRect::MakeXYWH(content.left(), y, 200.0F, 32.0F);
    DrawToolbarButton(
        canvas,
        enc_btn_,
        EncryptionLabel(draft_.encryption),
        body_font,
        palette,
        enc_btn_.contains(mouse_x_, mouse_y_),
        false,
        true
    );
    y += 44.0F;

    const float half_w = content.width() * 0.5F - 8.0F;
    dht_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
    pex_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
    y += 32.0F;
    lsd_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
    upnp_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
    y += 32.0F;
    theme_box_ = SkRect::MakeXYWH(content.left(), y, content.width(), 28.0F);

    dht_anim_.SetTarget(draft_.enable_dht ? 1.0F : 0.0F);
    pex_anim_.SetTarget(draft_.enable_pex ? 1.0F : 0.0F);
    lsd_anim_.SetTarget(draft_.enable_lsd ? 1.0F : 0.0F);
    upnp_anim_.SetTarget(draft_.enable_port_mapping ? 1.0F : 0.0F);
    theme_anim_.SetTarget(draft_.dark_theme ? 1.0F : 0.0F);

    DrawCheckbox(canvas, dht_box_, draft_.enable_dht, "DHT", body_font, palette, dht_anim_.current);
    DrawCheckbox(
        canvas, pex_box_, draft_.enable_pex, "Peer exchange (PEX)", body_font, palette, pex_anim_.current
    );
    DrawCheckbox(
        canvas, lsd_box_, draft_.enable_lsd, "Local peer discovery", body_font, palette, lsd_anim_.current
    );
    DrawCheckbox(
        canvas, upnp_box_, draft_.enable_port_mapping, "UPnP / NAT-PMP", body_font, palette, upnp_anim_.current
    );
    DrawCheckbox(canvas, theme_box_, draft_.dark_theme, "Dark mode", body_font, palette, theme_anim_.current);

    ok_btn_ = SkRect::MakeXYWH(content.right() - 96.0F, content.bottom() - 32.0F, 96.0F, 32.0F);
    cancel_btn_ = SkRect::MakeXYWH(ok_btn_.left() - 104.0F, content.bottom() - 32.0F, 96.0F, 32.0F);
    DrawToolbarButton(
        canvas,
        cancel_btn_,
        "Cancel",
        body_font,
        palette,
        cancel_btn_.contains(mouse_x_, mouse_y_),
        false,
        true
    );
    DrawToolbarButton(
        canvas,
        ok_btn_,
        "Save",
        body_font,
        palette,
        ok_btn_.contains(mouse_x_, mouse_y_),
        false,
        true,
        true
    );
}

bool SettingsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    return true;
}

bool SettingsDialog::OnMouseDown(
    float x,
    float y,
    const std::function<std::optional<std::filesystem::path>()>& pick_folder
) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    auto blur_all = [&]() {
        save_dir_input_.Blur();
        port_input_.Blur();
        dl_limit_input_.Blur();
        ul_limit_input_.Blur();
    };

    if (save_rect_.contains(x, y)) {
        blur_all();
        save_dir_input_.Focus();
        return true;
    }
    if (port_rect_.contains(x, y)) {
        blur_all();
        port_input_.Focus();
        return true;
    }
    if (dl_rect_.contains(x, y)) {
        blur_all();
        dl_limit_input_.Focus();
        return true;
    }
    if (ul_rect_.contains(x, y)) {
        blur_all();
        ul_limit_input_.Focus();
        return true;
    }
    if (browse_btn_.contains(x, y) && pick_folder) {
        if (auto dir = pick_folder()) {
            save_dir_input_.SetText(dir->string());
        }
        return true;
    }
    if (enc_btn_.contains(x, y)) {
        const auto next = (static_cast<std::uint8_t>(draft_.encryption) + 1U) % 3U;
        draft_.encryption = static_cast<EncryptionPolicy>(next);
        return true;
    }
    if (dht_box_.contains(x, y)) {
        draft_.enable_dht = !draft_.enable_dht;
        return true;
    }
    if (pex_box_.contains(x, y)) {
        draft_.enable_pex = !draft_.enable_pex;
        return true;
    }
    if (lsd_box_.contains(x, y)) {
        draft_.enable_lsd = !draft_.enable_lsd;
        return true;
    }
    if (upnp_box_.contains(x, y)) {
        draft_.enable_port_mapping = !draft_.enable_port_mapping;
        return true;
    }
    if (theme_box_.contains(x, y)) {
        draft_.dark_theme = !draft_.dark_theme;
        return true;
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        TrySave();
        return true;
    }
    return true;
}

void SettingsDialog::TrySave() {
    draft_.download_dir = save_dir_input_.text.empty()
        ? std::filesystem::path("downloads")
        : std::filesystem::path(save_dir_input_.text);
    const std::uint64_t p = ParseUintOr(port_input_.text, draft_.listen_port);
    draft_.listen_port = static_cast<std::uint16_t>(std::clamp<std::uint64_t>(p, 1, 65535));
    draft_.download_limit_bps = ParseUintOr(dl_limit_input_.text, 0) * 1024ULL;
    draft_.upload_limit_bps = ParseUintOr(ul_limit_input_.text, 0) * 1024ULL;
    result_ = draft_;
    Close();
}

bool SettingsDialog::OnKeyDown(
    std::uint32_t vk,
    bool ctrl,
    bool shift,
    const std::function<std::string()>& get_clipboard
) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        TrySave();
        return true;
    }
    if (vk == VK_TAB) {
        std::array<TextInputState*, 4> fields{
            &save_dir_input_, &port_input_, &dl_limit_input_, &ul_limit_input_
        };
        std::size_t cur = 0;
        bool found = false;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i]->focused) {
                cur = i;
                found = true;
            }
            fields[i]->Blur();
        }
        const std::size_t next = !found
            ? 0
            : (shift ? (cur + fields.size() - 1U) % fields.size() : (cur + 1U) % fields.size());
        fields[next]->Focus(true);
        return true;
    }
    TextInputState* active = FocusedInput();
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

bool SettingsDialog::OnChar(std::uint32_t codepoint) {
    if (!open_) {
        return false;
    }
    if (TextInputState* active = FocusedInput(); active != nullptr) {
        active->InsertChar(codepoint);
    }
    return true;
}

std::optional<SessionSettings> SettingsDialog::TakeSavedSettings() {
    auto out = std::move(result_);
    result_.reset();
    return out;
}

bool SettingsDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = false;
    active |= dht_anim_.Step(dt_sec, animations_enabled);
    active |= pex_anim_.Step(dt_sec, animations_enabled);
    active |= lsd_anim_.Step(dt_sec, animations_enabled);
    active |= upnp_anim_.Step(dt_sec, animations_enabled);
    active |= theme_anim_.Step(dt_sec, animations_enabled);
    return active;
}

bool SettingsDialog::IsAnimating() const noexcept {
    return dht_anim_.IsActive() || pex_anim_.IsActive() || lsd_anim_.IsActive() ||
           upnp_anim_.IsActive() || theme_anim_.IsActive();
}

TextInputState* SettingsDialog::FocusedInput() noexcept {
    if (save_dir_input_.focused) {
        return &save_dir_input_;
    }
    if (port_input_.focused) {
        return &port_input_;
    }
    if (dl_limit_input_.focused) {
        return &dl_limit_input_;
    }
    if (ul_limit_input_.focused) {
        return &ul_limit_input_;
    }
    return nullptr;
}

} // namespace harbour
