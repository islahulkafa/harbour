#include "ui/torrent_options_dialog.hpp"

#include "ui/table_model.hpp"
#include "ui/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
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

constexpr std::array<std::string_view, 3> kOptionTabs{"Limits & Peer", "Trackers", "WebSeeds"};

[[nodiscard]] std::uint64_t ParseUintOr(std::string_view text, std::uint64_t fallback) noexcept {
    if (text.empty()) {
        return fallback;
    }
    std::uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    return (ec == std::errc() && ptr == text.data() + text.size()) ? val : fallback;
}

[[nodiscard]] std::optional<Endpoint> ParseEndpointText(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1U);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1U);
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view host = text.substr(0, colon);
    if (host.size() >= 2U && host.front() == '[' && host.back() == ']') {
        host = host.substr(1U, host.size() - 2U);
    }
    std::uint16_t port = 0;
    const std::string_view port_sv = text.substr(colon + 1U);
    const auto [ptr, ec] = std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), port);
    if (ec != std::errc{} || ptr != port_sv.data() + port_sv.size() || port == 0U) {
        return std::nullopt;
    }
    auto ip = IpAddress::Parse(host);
    if (!ip.has_value()) {
        return std::nullopt;
    }
    return Endpoint{*ip, port};
}

} // namespace

void TorrentOptionsDialog::Open(const TorrentSnapshot& snap) {
    torrent_id_ = snap.id;
    active_tab_ = Tab::Limits;

    dl_input_.SetText(std::to_string(snap.download_limit_bps / 1024ULL));
    dl_input_.placeholder = "0";
    ul_input_.SetText(std::to_string(snap.upload_limit_bps / 1024ULL));
    ul_input_.placeholder = "0";
    if (snap.seed_ratio_override < 0.0) {
        ratio_ovr_input_.SetText("-1");
    } else {
        ratio_ovr_input_.SetText(std::format("{:.2f}", snap.seed_ratio_override));
    }
    ratio_ovr_input_.placeholder = "-1 = global, 0 = off";
    time_ovr_input_.SetText(std::to_string(snap.seed_time_override_minutes));
    time_ovr_input_.placeholder = "-1 = global, 0 = off";
    peer_input_.SetText({});
    peer_input_.placeholder = "ip:port (e.g. 127.0.0.1:51413)";
    tracker_input_.SetText({});
    tracker_input_.placeholder = "http:// or udp:// tracker URL";
    webseed_input_.SetText({});
    webseed_input_.placeholder = "http:// or https:// BEP 19 URL";
    BlurAll();

    trackers_.clear();
    for (const auto& t : snap.trackers) {
        if (!t.url.empty()) {
            trackers_.push_back(t.url);
        }
    }
    web_seeds_.clear();
    for (const auto& ws : snap.web_seeds) {
        if (!ws.url.empty()) {
            web_seeds_.push_back(ws.url);
        }
    }
    selected_tracker_.reset();
    selected_webseed_.reset();
    list_scroll_ = {};
    error_text_.clear();
    submission_.reset();
    hovered_tab_.reset();
    for (auto& a : tab_hover_anims_) {
        a.Snap(0.0F);
    }
    tab_indicator_anim_.Snap(TabBarActiveIndicatorX(
        SkRect::MakeXYWH(20.0F, 12.0F, 520.0F, 34.0F), kOptionTabs.size(), 0U
    ));
    open_ = true;
}

void TorrentOptionsDialog::BlurAll() noexcept {
    dl_input_.Blur();
    ul_input_.Blur();
    ratio_ovr_input_.Blur();
    time_ovr_input_.Blur();
    peer_input_.Blur();
    tracker_input_.Blur();
    webseed_input_.Blur();
}

void TorrentOptionsDialog::Draw(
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
        SkRect::MakeLTRB(20.0F, 12.0F, std::max(40.0F, win_w - 20.0F), std::max(40.0F, win_h - 16.0F));

    tab_bar_rect_ = SkRect::MakeXYWH(content.left(), content.top(), content.width(), 34.0F);
    const std::size_t tab_idx = static_cast<std::size_t>(active_tab_);
    tab_indicator_anim_.SetTarget(
        TabBarActiveIndicatorX(tab_bar_rect_, kOptionTabs.size(), tab_idx)
    );
    std::array<float, 3> hover_alphas{};
    for (std::size_t i = 0; i < 3; ++i) {
        tab_hover_anims_[i].SetTarget(
            (hovered_tab_.has_value() && *hovered_tab_ == i && i != tab_idx) ? 1.0F : 0.0F
        );
        hover_alphas[i] = tab_hover_anims_[i].current;
    }
    DrawTabBar(
        canvas,
        tab_bar_rect_,
        kOptionTabs,
        tab_idx,
        hovered_tab_,
        body_font,
        palette,
        tab_indicator_anim_.current,
        hover_alphas
    );

    dl_rect_ = SkRect::MakeEmpty();
    ul_rect_ = SkRect::MakeEmpty();
    ratio_ovr_rect_ = SkRect::MakeEmpty();
    time_ovr_rect_ = SkRect::MakeEmpty();
    peer_rect_ = SkRect::MakeEmpty();
    add_peer_btn_ = SkRect::MakeEmpty();
    tracker_rect_ = SkRect::MakeEmpty();
    add_tracker_btn_ = SkRect::MakeEmpty();
    remove_tracker_btn_ = SkRect::MakeEmpty();
    webseed_rect_ = SkRect::MakeEmpty();
    add_webseed_btn_ = SkRect::MakeEmpty();
    remove_webseed_btn_ = SkRect::MakeEmpty();
    list_rect_ = SkRect::MakeEmpty();

    ok_btn_ = SkRect::MakeXYWH(content.right() - 96.0F, content.bottom() - 32.0F, 96.0F, 32.0F);
    cancel_btn_ = SkRect::MakeXYWH(ok_btn_.left() - 104.0F, content.bottom() - 32.0F, 96.0F, 32.0F);

    float y = tab_bar_rect_.bottom() + 18.0F;
    const float half_w = content.width() * 0.5F - 8.0F;

    if (active_tab_ == Tab::Limits) {
        DrawTextBox(
            canvas,
            "Max download (KiB/s, 0 = unlimited)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, half_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Max upload (KiB/s, 0 = unlimited)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F)
        );
        y += 20.0F;
        dl_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        ul_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, dl_rect_, dl_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, ul_rect_, ul_input_, body_font, palette, cursor_visible);
        y += 48.0F;

        DrawTextBox(
            canvas,
            "Seed ratio override (-1 global, 0 off)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, half_w, 16.0F)
        );
        DrawTextBox(
            canvas,
            "Seed time (min, -1 global, 0 off)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 16.0F)
        );
        y += 20.0F;
        ratio_ovr_rect_ = SkRect::MakeXYWH(content.left(), y, half_w, 32.0F);
        time_ovr_rect_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 32.0F);
        DrawSearchInput(canvas, ratio_ovr_rect_, ratio_ovr_input_, body_font, palette, cursor_visible);
        DrawSearchInput(canvas, time_ovr_rect_, time_ovr_input_, body_font, palette, cursor_visible);
        y += 48.0F;

        DrawTextBox(
            canvas,
            "Add Peer manually (ip:port)",
            body_font,
            palette.text_secondary,
            SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F)
        );
        y += 20.0F;
        peer_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 96.0F, 32.0F);
        add_peer_btn_ = SkRect::MakeXYWH(peer_rect_.right() + 8.0F, y, 88.0F, 32.0F);
        DrawSearchInput(canvas, peer_rect_, peer_input_, body_font, palette, cursor_visible);
        DrawToolbarButton(
            canvas,
            add_peer_btn_,
            "Add Peer",
            body_font,
            palette,
            add_peer_btn_.contains(mouse_x_, mouse_y_),
            false,
            true
        );
    } else {
        const bool is_tr = (active_tab_ == Tab::Trackers);
        TextInputState& input = is_tr ? tracker_input_ : webseed_input_;
        const std::vector<std::string>& items = is_tr ? trackers_ : web_seeds_;
        const std::optional<std::size_t> sel = is_tr ? selected_tracker_ : selected_webseed_;

        SkRect& in_rect = is_tr ? tracker_rect_ : webseed_rect_;
        SkRect& add_btn = is_tr ? add_tracker_btn_ : add_webseed_btn_;
        SkRect& rem_btn = is_tr ? remove_tracker_btn_ : remove_webseed_btn_;

        in_rect = SkRect::MakeXYWH(content.left(), y, content.width() - 180.0F, 32.0F);
        add_btn = SkRect::MakeXYWH(in_rect.right() + 8.0F, y, 80.0F, 32.0F);
        rem_btn = SkRect::MakeXYWH(add_btn.right() + 8.0F, y, 84.0F, 32.0F);
        DrawSearchInput(canvas, in_rect, input, body_font, palette, cursor_visible);
        DrawToolbarButton(
            canvas, add_btn, "Add", body_font, palette, add_btn.contains(mouse_x_, mouse_y_), false, true
        );
        DrawToolbarButton(
            canvas,
            rem_btn,
            "Remove",
            body_font,
            palette,
            rem_btn.contains(mouse_x_, mouse_y_) && sel.has_value(),
            false,
            sel.has_value()
        );
        y += 42.0F;

        list_rect_ = SkRect::MakeLTRB(content.left(), y, content.right(), ok_btn_.top() - 28.0F);
        const SkRRect frame = SkRRect::MakeRectXY(list_rect_, 2.0F, 2.0F);
        SkPaint lbg;
        lbg.setColor(ToSkColor(palette.bg_canvas));
        canvas->drawRRect(frame, lbg);
        SkPaint lborder;
        lborder.setAntiAlias(true);
        lborder.setStyle(SkPaint::kStroke_Style);
        lborder.setStrokeWidth(1.0F);
        lborder.setColor(ToSkColor(palette.border_subtle));
        canvas->drawRRect(frame, lborder);

        constexpr float kRowH = 26.0F;
        list_scroll_.SetBounds(static_cast<float>(items.size()) * kRowH, list_rect_.height());
        const auto vis =
            ComputeVisibleRows(items.size(), kRowH, list_scroll_.offset_y, list_rect_.height());

        canvas->save();
        canvas->clipRRect(frame, true);
        if (items.empty()) {
            DrawTextBox(
                canvas,
                is_tr ? "No trackers configured" : "No WebSeeds configured",
                body_font,
                palette.text_muted,
                list_rect_,
                TextAlign::Center,
                true
            );
        }
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float ry = list_rect_.top() + static_cast<float>(i) * kRowH - list_scroll_.offset_y;
            const SkRect row = SkRect::MakeXYWH(list_rect_.left() + 4.0F, ry, list_rect_.width() - 8.0F, kRowH);
            if (sel.has_value() && *sel == i) {
                SkPaint sbg;
                sbg.setColor(ToSkColor(palette.bg_selected));
                canvas->drawRRect(SkRRect::MakeRectXY(row, 2.0F, 2.0F), sbg);
            }
            DrawTextBox(
                canvas,
                items[i],
                body_font,
                (sel.has_value() && *sel == i) ? palette.text_on_accent : palette.text_primary,
                SkRect::MakeLTRB(row.left() + 8.0F, row.top(), row.right() - 8.0F, row.bottom()),
                TextAlign::Left,
                true
            );
        }
        canvas->restore();
    }

    if (!error_text_.empty()) {
        DrawTextBox(
            canvas,
            error_text_,
            body_font,
            palette.status_error,
            SkRect::MakeLTRB(content.left(), ok_btn_.top(), cancel_btn_.left() - 8.0F, ok_btn_.bottom()),
            TextAlign::Left,
            true
        );
    }

    DrawDialogFooter(canvas, content, ok_btn_.top() - 12.0F, palette);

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

bool TorrentOptionsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    hovered_tab_ = HitTestTabBar(tab_bar_rect_, kOptionTabs.size(), x, y);
    return true;
}

CursorShape TorrentOptionsDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (dl_rect_.contains(x, y) || ul_rect_.contains(x, y) ||
        ratio_ovr_rect_.contains(x, y) || time_ovr_rect_.contains(x, y) ||
        peer_rect_.contains(x, y) || tracker_rect_.contains(x, y) ||
        webseed_rect_.contains(x, y)) {
        return CursorShape::IBeam;
    }
    if (HitTestTabBar(tab_bar_rect_, kOptionTabs.size(), x, y).has_value() ||
        ok_btn_.contains(x, y) || cancel_btn_.contains(x, y) ||
        add_peer_btn_.contains(x, y) || add_tracker_btn_.contains(x, y) ||
        remove_tracker_btn_.contains(x, y) || add_webseed_btn_.contains(x, y) ||
        remove_webseed_btn_.contains(x, y) || list_rect_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool TorrentOptionsDialog::OnMouseDown(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (const auto hit_tab = HitTestTabBar(tab_bar_rect_, kOptionTabs.size(), x, y)) {
        active_tab_ = static_cast<Tab>(*hit_tab);
        list_scroll_ = {};
        BlurAll();
        return true;
    }
    if (dl_rect_.contains(x, y)) {
        BlurAll();
        dl_input_.Focus();
        return true;
    }
    if (ul_rect_.contains(x, y)) {
        BlurAll();
        ul_input_.Focus();
        return true;
    }
    if (ratio_ovr_rect_.contains(x, y)) {
        BlurAll();
        ratio_ovr_input_.Focus();
        return true;
    }
    if (time_ovr_rect_.contains(x, y)) {
        BlurAll();
        time_ovr_input_.Focus();
        return true;
    }
    if (peer_rect_.contains(x, y)) {
        BlurAll();
        peer_input_.Focus();
        return true;
    }
    if (add_peer_btn_.contains(x, y)) {
        auto ep = ParseEndpointText(peer_input_.text);
        if (!ep.has_value()) {
            error_text_ = "Invalid ip:port";
            return true;
        }
        error_text_.clear();
        TrySave(false);
        submission_->manual_peer = *ep;
        peer_input_.SetText({});
        return true;
    }
    if (tracker_rect_.contains(x, y)) {
        BlurAll();
        tracker_input_.Focus();
        return true;
    }
    if (add_tracker_btn_.contains(x, y) && !tracker_input_.text.empty()) {
        trackers_.push_back(tracker_input_.text);
        tracker_input_.SetText({});
        error_text_.clear();
        return true;
    }
    if (remove_tracker_btn_.contains(x, y) && selected_tracker_.has_value() &&
        *selected_tracker_ < trackers_.size()) {
        trackers_.erase(trackers_.begin() + static_cast<std::ptrdiff_t>(*selected_tracker_));
        selected_tracker_.reset();
        return true;
    }
    if (webseed_rect_.contains(x, y)) {
        BlurAll();
        webseed_input_.Focus();
        return true;
    }
    if (add_webseed_btn_.contains(x, y) && !webseed_input_.text.empty()) {
        if (!webseed_input_.text.starts_with("http://") &&
            !webseed_input_.text.starts_with("https://")) {
            error_text_ = "WebSeed must start with http:// or https://";
            return true;
        }
        web_seeds_.push_back(webseed_input_.text);
        webseed_input_.SetText({});
        error_text_.clear();
        return true;
    }
    if (remove_webseed_btn_.contains(x, y) && selected_webseed_.has_value() &&
        *selected_webseed_ < web_seeds_.size()) {
        web_seeds_.erase(web_seeds_.begin() + static_cast<std::ptrdiff_t>(*selected_webseed_));
        selected_webseed_.reset();
        return true;
    }
    if (list_rect_.contains(x, y)) {
        constexpr float kRowH = 26.0F;
        const float rel_y = y - list_rect_.top() + list_scroll_.offset_y;
        const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
        if (active_tab_ == Tab::Trackers && idx < trackers_.size()) {
            selected_tracker_ = idx;
        } else if (active_tab_ == Tab::WebSeeds && idx < web_seeds_.size()) {
            selected_webseed_ = idx;
        }
        return true;
    }
    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        TrySave(true);
        return true;
    }
    return true;
}

bool TorrentOptionsDialog::OnMouseWheel(float delta_y) {
    if (!open_) {
        return false;
    }
    if (list_rect_.contains(mouse_x_, mouse_y_)) {
        list_scroll_.ScrollBy(-delta_y * 42.0F);
    }
    return true;
}

void TorrentOptionsDialog::TrySave(bool close_after) {
    TorrentOptionsSubmission sub;
    sub.torrent_id = torrent_id_;
    sub.download_limit_bps = ParseUintOr(dl_input_.text, 0) * 1024ULL;
    sub.upload_limit_bps = ParseUintOr(ul_input_.text, 0) * 1024ULL;
    try {
        sub.seed_ratio_override = ratio_ovr_input_.text.empty() ? -1.0 : std::stod(ratio_ovr_input_.text);
    } catch (...) {
        sub.seed_ratio_override = -1.0;
    }
    try {
        sub.seed_time_override_minutes =
            time_ovr_input_.text.empty() ? -1 : static_cast<std::int32_t>(std::stoi(time_ovr_input_.text));
    } catch (...) {
        sub.seed_time_override_minutes = -1;
    }
    for (const auto& t : trackers_) {
        if (!t.empty()) {
            sub.trackers.push_back({t});
        }
    }
    sub.web_seeds = web_seeds_;
    submission_ = std::move(sub);
    if (close_after) {
        Close();
    }
}

bool TorrentOptionsDialog::OnKeyDown(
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
        TrySave(true);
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

bool TorrentOptionsDialog::OnChar(std::uint32_t codepoint) {
    if (!open_) {
        return false;
    }
    if (TextInputState* active = FocusedInput(); active != nullptr) {
        active->InsertChar(codepoint);
    }
    return true;
}

bool TorrentOptionsDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = tab_indicator_anim_.Step(dt_sec, animations_enabled);
    for (auto& a : tab_hover_anims_) {
        active |= a.Step(dt_sec, animations_enabled);
    }
    return active;
}

bool TorrentOptionsDialog::IsAnimating() const noexcept {
    return tab_indicator_anim_.IsActive() ||
           std::any_of(tab_hover_anims_.begin(), tab_hover_anims_.end(), [](const auto& a) {
               return a.IsActive();
           });
}

std::optional<TorrentOptionsSubmission> TorrentOptionsDialog::TakeSubmission() {
    auto out = std::move(submission_);
    submission_.reset();
    return out;
}

TextInputState* TorrentOptionsDialog::FocusedInput() noexcept {
    for (TextInputState* in : {&dl_input_, &ul_input_, &ratio_ovr_input_, &time_ovr_input_, &peer_input_, &tracker_input_, &webseed_input_}) {
        if (in->focused) {
            return in;
        }
    }
    return nullptr;
}

} // namespace harbour
