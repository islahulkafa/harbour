#include "ui/dialogs/torrent_options_dialog.hpp"

#include "ui/layout/table_model.hpp"
#include "ui/widgets/widgets.hpp"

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
    while (!text.empty() && text.front() == ' ')
        text.remove_prefix(1U);
    while (!text.empty() && text.back() == ' ')
        text.remove_suffix(1U);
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

void TorrentOptionsDialog::Open(const TorrentSnapshot& snap, Tab initial_tab) {
    is_batch_ = false;
    batch_ids_.clear();
    torrent_id_ = snap.id;
    active_tab_ = initial_tab;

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
    sequential_ = snap.sequential;
    first_last_piece_priority_ = snap.first_last_piece_priority;
    super_seeding_ = snap.super_seeding;
    initial_completion_mode_ = snap.completion_mode_override;
    completion_mode_ = initial_completion_mode_;
    selected_tracker_.reset();
    selected_webseed_.reset();
    list_scroll_ = {};
    error_text_.clear();
    submission_.reset();
    hovered_tab_.reset();
    completion_dropdown_.Close();
    open_ = true;
}

void TorrentOptionsDialog::OpenBatch(std::span<const TorrentSnapshot* const> snaps) {
    if (snaps.empty()) {
        return;
    }
    if (snaps.size() == 1U) {
        Open(*snaps[0]);
        return;
    }
    is_batch_ = true;
    torrent_id_ = 0U;
    batch_ids_.clear();
    std::vector<BatchTorrentOptionValues> vals;
    vals.reserve(snaps.size());
    for (const TorrentSnapshot* s : snaps) {
        batch_ids_.push_back(s->id);
        vals.push_back(BatchTorrentOptionValues{
            .download_limit_bps = s->download_limit_bps,
            .upload_limit_bps = s->upload_limit_bps,
            .seed_ratio_override = s->seed_ratio_override,
            .seed_time_override_minutes = s->seed_time_override_minutes,
        });
    }
    const auto init = ComputeBatchTorrentOptionsInit(vals);
    active_tab_ = Tab::Limits;

    dl_input_.SetText(init.download_limit_bps.has_value()
                          ? std::to_string(*init.download_limit_bps / 1024ULL)
                          : std::string{});
    dl_input_.placeholder = "(keep existing)";
    ul_input_.SetText(init.upload_limit_bps.has_value()
                          ? std::to_string(*init.upload_limit_bps / 1024ULL)
                          : std::string{});
    ul_input_.placeholder = "(keep existing)";
    if (!init.seed_ratio_override.has_value()) {
        ratio_ovr_input_.SetText({});
    } else if (*init.seed_ratio_override < 0.0) {
        ratio_ovr_input_.SetText("-1");
    } else {
        ratio_ovr_input_.SetText(std::format("{:.2f}", *init.seed_ratio_override));
    }
    ratio_ovr_input_.placeholder = "(keep existing)";
    time_ovr_input_.SetText(init.seed_time_override_minutes.has_value()
                                ? std::to_string(*init.seed_time_override_minutes)
                                : std::string{});
    time_ovr_input_.placeholder = "(keep existing)";
    peer_input_.SetText({});
    tracker_input_.SetText({});
    webseed_input_.SetText({});
    BlurAll();

    trackers_.clear();
    web_seeds_.clear();
    selected_tracker_.reset();
    selected_webseed_.reset();
    list_scroll_ = {};
    error_text_.clear();
    submission_.reset();
    hovered_tab_.reset();
    completion_dropdown_.Close();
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

void TorrentOptionsDialog::Draw(SkCanvas* canvas, float win_w, float win_h,
                                const DialogFonts& fonts, const ThemePalette& palette,
                                bool cursor_visible) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;
    canvas->clear(ToSkColor(palette.bg_surface));

    constexpr float kTabH = 34.0F;
    const SkRect tab_bar = SkRect::MakeXYWH(0.0F, 0.0F, win_w, kTabH);
    SkPaint tab_bg;
    tab_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(tab_bar, tab_bg);
    SkPaint tab_sep;
    tab_sep.setColor(ToSkColor(palette.border_subtle));
    canvas->drawLine(0.0F, kTabH - 0.5F, win_w, kTabH - 0.5F, tab_sep);

    constexpr std::array<float, 3> kTabWidths{144.0F, 118.0F, 122.0F};
    constexpr std::array<IconId, 3> kTabIcons{IconId::SpeedLimit, IconId::Globe, IconId::Network};
    const std::size_t visible_tabs = is_batch_ ? 1U : 3U;
    float tx = 0.0F;
    for (std::size_t i = 0; i < 3; ++i) {
        if (i < visible_tabs) {
            tab_rects_[i] = SkRect::MakeXYWH(tx, 0.0F, kTabWidths[i], kTabH);
            tx += kTabWidths[i];
        } else {
            tab_rects_[i] = SkRect::MakeEmpty();
        }
    }

    const std::size_t tab_idx = static_cast<std::size_t>(active_tab_);
    for (std::size_t i = 0; i < visible_tabs; ++i) {
        const bool is_active = (i == tab_idx);
        const bool is_hovered = (hovered_tab_.has_value() && *hovered_tab_ == i);
        const ColorRgba icon_col = is_active ? palette.accent_primary : palette.text_secondary;
        DrawClassicTabButton(canvas, tab_rects_[i], kOptionTabs[i], kTabIcons[i], icon_col,
                             fonts.body, palette, is_active, is_hovered, false);
    }

    dl_rect_ = SkRect::MakeEmpty();
    ul_rect_ = SkRect::MakeEmpty();
    ratio_ovr_rect_ = SkRect::MakeEmpty();
    time_ovr_rect_ = SkRect::MakeEmpty();
    peer_rect_ = SkRect::MakeEmpty();
    add_peer_btn_ = SkRect::MakeEmpty();
    seq_box_ = SkRect::MakeEmpty();
    first_last_box_ = SkRect::MakeEmpty();
    super_seed_box_ = SkRect::MakeEmpty();
    after_download_btn_ = SkRect::MakeEmpty();
    tracker_rect_ = SkRect::MakeEmpty();
    add_tracker_btn_ = SkRect::MakeEmpty();
    remove_tracker_btn_ = SkRect::MakeEmpty();
    webseed_rect_ = SkRect::MakeEmpty();
    add_webseed_btn_ = SkRect::MakeEmpty();
    remove_webseed_btn_ = SkRect::MakeEmpty();
    list_rect_ = SkRect::MakeEmpty();

    const float pad = DialogMetrics::kMargin;
    const SkRect inner =
        SkRect::MakeLTRB(pad, kTabH + pad, win_w - pad, win_h - DialogMetrics::kFooterH - pad);
    input_font_ = fonts.body;

    if (active_tab_ == Tab::Limits) {
        const SkRect bw_box =
            SkRect::MakeLTRB(inner.left(), inner.top(), inner.right(), inner.top() + 132.0F);
        DrawGroupBox(canvas, bw_box, "Bandwidth & Seeding", fonts.small, palette);

        const float gx = bw_box.left() + 12.0F;
        const float gw = bw_box.width() - 24.0F;
        const float half_w = gw * 0.5F - 6.0F;
        float gy = bw_box.top() + 20.0F;

        DrawTextBox(canvas, "Max download (KiB/s, 0 = unlimited)", fonts.small,
                    palette.text_secondary, SkRect::MakeXYWH(gx, gy, half_w, 14.0F));
        DrawTextBox(canvas, "Max upload (KiB/s, 0 = unlimited)", fonts.small,
                    palette.text_secondary,
                    SkRect::MakeXYWH(gx + half_w + 12.0F, gy, half_w, 14.0F));
        gy += 16.0F;
        dl_rect_ = SkRect::MakeXYWH(gx, gy, half_w, 26.0F);
        ul_rect_ = SkRect::MakeXYWH(gx + half_w + 12.0F, gy, half_w, 26.0F);
        DrawSearchInput(canvas, dl_rect_, dl_input_, fonts.body, palette, cursor_visible);
        DrawSearchInput(canvas, ul_rect_, ul_input_, fonts.body, palette, cursor_visible);
        gy += 34.0F;

        DrawTextBox(canvas, "Seed ratio override (-1 global, 0 off)", fonts.small,
                    palette.text_secondary, SkRect::MakeXYWH(gx, gy, half_w, 14.0F));
        DrawTextBox(canvas, "Seed time (min, -1 global, 0 off)", fonts.small,
                    palette.text_secondary,
                    SkRect::MakeXYWH(gx + half_w + 12.0F, gy, half_w, 14.0F));
        gy += 16.0F;
        ratio_ovr_rect_ = SkRect::MakeXYWH(gx, gy, half_w, 26.0F);
        time_ovr_rect_ = SkRect::MakeXYWH(gx + half_w + 12.0F, gy, half_w, 26.0F);
        DrawSearchInput(canvas, ratio_ovr_rect_, ratio_ovr_input_, fonts.body, palette,
                        cursor_visible);
        DrawSearchInput(canvas, time_ovr_rect_, time_ovr_input_, fonts.body, palette,
                        cursor_visible);

        if (is_batch_) {
            DrawTextBox(
                canvas,
                std::format("Applying to {} selected torrents (leave blank to keep existing)",
                            batch_ids_.size()),
                fonts.small, palette.text_muted,
                SkRect::MakeLTRB(inner.left(), bw_box.bottom() + 14.0F, inner.right(),
                                 bw_box.bottom() + 36.0F));
        } else {
            const SkRect mode_box = SkRect::MakeLTRB(inner.left(), bw_box.bottom() + 10.0F,
                                                     inner.right(), bw_box.bottom() + 92.0F);
            DrawGroupBox(canvas, mode_box, "Download & Seeding Modes", fonts.small, palette);
            const float my = mode_box.top() + 24.0F;
            const float mode_w = (gw - 12.0F) / 3.0F;
            seq_box_ = SkRect::MakeXYWH(gx, my, mode_w, 22.0F);
            first_last_box_ = SkRect::MakeXYWH(seq_box_.right() + 6.0F, my, mode_w, 22.0F);
            super_seed_box_ = SkRect::MakeXYWH(first_last_box_.right() + 6.0F, my, mode_w, 22.0F);
            DrawCheckbox(canvas, seq_box_, sequential_, "Sequential order", fonts.body, palette);
            DrawCheckbox(canvas, first_last_box_, first_last_piece_priority_,
                         "First/last pieces first", fonts.body, palette);
            DrawCheckbox(canvas, super_seed_box_, super_seeding_, "Super seeding mode", fonts.body,
                         palette);

            const std::array<std::string_view, 3> labels{"Use global", "Seed", "Pause on complete"};
            DrawTextBox(canvas, "After download", fonts.small, palette.text_secondary,
                        SkRect::MakeXYWH(gx, my + 28.0F, 104.0F, 26.0F));
            after_download_btn_ = SkRect::MakeXYWH(gx + 110.0F, my + 28.0F, 180.0F, 26.0F);
            DrawDropdownTrigger(canvas, after_download_btn_,
                                labels[static_cast<std::size_t>(completion_mode_)], fonts.body,
                                palette, after_download_btn_.contains(mouse_x_, mouse_y_),
                                completion_dropdown_.open);

            const SkRect peer_box = SkRect::MakeLTRB(inner.left(), mode_box.bottom() + 10.0F,
                                                     inner.right(), mode_box.bottom() + 84.0F);
            DrawGroupBox(canvas, peer_box, "Manual Peer", fonts.small, palette);
            float py = peer_box.top() + 20.0F;
            DrawTextBox(canvas, "Peer endpoint (ip:port)", fonts.small, palette.text_secondary,
                        SkRect::MakeXYWH(gx, py, gw, 14.0F));
            py += 16.0F;
            peer_rect_ = SkRect::MakeXYWH(gx, py, gw - 96.0F, 26.0F);
            add_peer_btn_ = SkRect::MakeXYWH(peer_rect_.right() + 8.0F, py, 88.0F, 26.0F);
            DrawSearchInput(canvas, peer_rect_, peer_input_, fonts.body, palette, cursor_visible);
            DrawToolbarButton(canvas, add_peer_btn_, "Add Peer", fonts.body, palette,
                              add_peer_btn_.contains(mouse_x_, mouse_y_), false, true);
        }
    } else {
        const bool is_tr = (active_tab_ == Tab::Trackers);
        TextInputState& input = is_tr ? tracker_input_ : webseed_input_;
        const std::vector<std::string>& items = is_tr ? trackers_ : web_seeds_;
        const std::optional<std::size_t> sel = is_tr ? selected_tracker_ : selected_webseed_;

        SkRect& in_rect = is_tr ? tracker_rect_ : webseed_rect_;
        SkRect& add_btn = is_tr ? add_tracker_btn_ : add_webseed_btn_;
        SkRect& rem_btn = is_tr ? remove_tracker_btn_ : remove_webseed_btn_;

        in_rect = SkRect::MakeXYWH(inner.left(), inner.top(), inner.width() - 172.0F, 26.0F);
        add_btn = SkRect::MakeXYWH(in_rect.right() + 8.0F, inner.top(), 76.0F, 26.0F);
        rem_btn = SkRect::MakeXYWH(add_btn.right() + 8.0F, inner.top(), 80.0F, 26.0F);
        DrawSearchInput(canvas, in_rect, input, fonts.body, palette, cursor_visible);
        const bool can_add = !input.text.empty();
        DrawToolbarButton(canvas, add_btn, "Add", fonts.body, palette,
                          can_add && add_btn.contains(mouse_x_, mouse_y_), false, can_add);
        DrawToolbarButton(canvas, rem_btn, "Remove", fonts.body, palette,
                          rem_btn.contains(mouse_x_, mouse_y_) && sel.has_value(), false,
                          sel.has_value());

        const SkRect outer_list =
            SkRect::MakeLTRB(inner.left(), in_rect.bottom() + 8.0F, inner.right(), inner.bottom());
        DrawInsetListFrame(canvas, outer_list, palette);

        constexpr float kHdrH = 22.0F;
        const SkRect hdr_rect =
            SkRect::MakeLTRB(outer_list.left() + 1.0F, outer_list.top() + 1.0F,
                             outer_list.right() - 1.0F, outer_list.top() + 1.0F + kHdrH);
        SkPaint hdr_bg;
        hdr_bg.setColor(ToSkColor(palette.bg_sidebar));
        canvas->drawRect(hdr_rect, hdr_bg);
        SkPaint hdr_line;
        hdr_line.setColor(ToSkColor(palette.border_subtle));
        canvas->drawLine(hdr_rect.left(), hdr_rect.bottom(), hdr_rect.right(), hdr_rect.bottom(),
                         hdr_line);
        DrawTextBox(canvas, is_tr ? "Tracker URL" : "WebSeed URL", fonts.small,
                    palette.text_secondary,
                    SkRect::MakeLTRB(hdr_rect.left() + 8.0F, hdr_rect.top(),
                                     hdr_rect.right() - 8.0F, hdr_rect.bottom()),
                    TextAlign::Left, true);

        list_rect_ = SkRect::MakeLTRB(outer_list.left() + 1.0F, hdr_rect.bottom(),
                                      outer_list.right() - 1.0F, outer_list.bottom() - 1.0F);

        constexpr float kRowH = 22.0F;
        list_scroll_.SetBounds(static_cast<float>(items.size()) * kRowH, list_rect_.height());
        const auto vis =
            ComputeVisibleRows(items.size(), kRowH, list_scroll_.offset_y, list_rect_.height());

        canvas->save();
        canvas->clipRect(list_rect_);
        if (items.empty()) {
            DrawTextBox(canvas, is_tr ? "No trackers configured" : "No WebSeeds configured",
                        fonts.body, palette.text_muted, list_rect_, TextAlign::Center, true);
        }
        for (std::size_t i = vis.first; i < vis.last_exclusive; ++i) {
            const float ry =
                list_rect_.top() + static_cast<float>(i) * kRowH - list_scroll_.offset_y;
            const SkRect row = SkRect::MakeXYWH(list_rect_.left(), ry, list_rect_.width(), kRowH);
            const bool is_sel = sel.has_value() && *sel == i;
            if (is_sel) {
                SkPaint sbg;
                sbg.setColor(ToSkColor(palette.bg_selected));
                canvas->drawRect(row, sbg);
            } else if (row.contains(mouse_x_, mouse_y_)) {
                SkPaint hbg;
                hbg.setColor(ToSkColor(palette.bg_elevated));
                canvas->drawRect(row, hbg);
            }
            DrawTextBox(canvas, items[i], fonts.body,
                        is_sel ? palette.text_on_accent : palette.text_primary,
                        SkRect::MakeLTRB(row.left() + 8.0F, row.top(),
                                         row.right() - 8.0F - list_scroll_.ScrollbarInset(10.0F),
                                         row.bottom()),
                        TextAlign::Left, true);
        }
        DrawScrollbar(canvas, list_rect_, list_scroll_, mouse_x_, mouse_y_, palette);
        canvas->restore();
    }

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);
    const auto [cancel_r, ok_r] = ComputeDialogFooterButtons(win_w, win_h);
    cancel_btn_ = ToSkRect(cancel_r);
    ok_btn_ = ToSkRect(ok_r);

    if (!error_text_.empty()) {
        DrawTextBox(canvas, error_text_, fonts.small, palette.status_error,
                    SkRect::MakeLTRB(DialogMetrics::kMargin, ok_btn_.top(),
                                     cancel_btn_.left() - 8.0F, ok_btn_.bottom()),
                    TextAlign::Left, true);
    }

    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts.body, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true);
    DrawToolbarButton(canvas, ok_btn_, "Save", fonts.body, palette,
                      ok_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    if (completion_dropdown_.open) {
        DrawDropdownPopup(canvas, completion_dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
    }
}

bool TorrentOptionsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    for (const auto& [inp, r] :
         std::array<std::pair<TextInputState*, SkRect>, 7>{{{&dl_input_, dl_rect_},
                                                            {&ul_input_, ul_rect_},
                                                            {&ratio_ovr_input_, ratio_ovr_rect_},
                                                            {&time_ovr_input_, time_ovr_rect_},
                                                            {&peer_input_, peer_rect_},
                                                            {&tracker_input_, tracker_rect_},
                                                            {&webseed_input_, webseed_rect_}}}) {
        if (inp->mouse_selecting && HandleTextInputMouseMove(*inp, r, input_font_, x)) {
            return true;
        }
    }
    if (list_scroll_.scrollbar_dragging) {
        list_scroll_.UpdateScrollbarDrag(
            ScrollState::ScrollbarTrackRect(UiRect{list_rect_.left(), list_rect_.top(),
                                                   list_rect_.width(), list_rect_.height()}),
            y);
        return true;
    }
    hovered_tab_.reset();
    for (std::size_t i = 0; i < 3; ++i) {
        if (tab_rects_[i].contains(x, y)) {
            hovered_tab_ = i;
            break;
        }
    }
    return true;
}

CursorShape TorrentOptionsDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (dl_rect_.contains(x, y) || ul_rect_.contains(x, y) || ratio_ovr_rect_.contains(x, y) ||
        time_ovr_rect_.contains(x, y) || peer_rect_.contains(x, y) ||
        tracker_rect_.contains(x, y) || webseed_rect_.contains(x, y)) {
        return CursorShape::IBeam;
    }
    for (const SkRect& r : tab_rects_) {
        if (r.contains(x, y)) {
            return CursorShape::Hand;
        }
    }
    const bool has_list_items = (active_tab_ == Tab::Trackers && !trackers_.empty()) ||
                                (active_tab_ == Tab::WebSeeds && !web_seeds_.empty());
    if (ok_btn_.contains(x, y) || cancel_btn_.contains(x, y) ||
        (!is_batch_ && !peer_input_.text.empty() && add_peer_btn_.contains(x, y)) ||
        (active_tab_ == Tab::Trackers &&
         ((!tracker_input_.text.empty() && add_tracker_btn_.contains(x, y)) ||
          (selected_tracker_.has_value() && remove_tracker_btn_.contains(x, y)))) ||
        (active_tab_ == Tab::WebSeeds &&
         ((!webseed_input_.text.empty() && add_webseed_btn_.contains(x, y)) ||
          (selected_webseed_.has_value() && remove_webseed_btn_.contains(x, y)))) ||
        (has_list_items && list_rect_.contains(x, y))) {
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

    if (completion_dropdown_.open) {
        if (const auto hit = completion_dropdown_.HitTestItem(x, y)) {
            completion_mode_ = static_cast<CompletionModeOverride>(*hit);
        }
        completion_dropdown_.Close();
        return true;
    }
    if (after_download_btn_.contains(x, y)) {
        BlurAll();
        completion_dropdown_.selected_index = static_cast<std::size_t>(completion_mode_);
        completion_dropdown_.options = {"Use global", "Seed", "Pause on complete"};
        LayoutDropdownPopup(completion_dropdown_,
                            UiRect{after_download_btn_.left(), after_download_btn_.top(),
                                   after_download_btn_.width(), after_download_btn_.height()},
                            win_w_, win_h_);
        return true;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        if (tab_rects_[i].contains(x, y)) {
            active_tab_ = static_cast<Tab>(i);
            list_scroll_ = {};
            BlurAll();
            return true;
        }
    }
    for (const auto& [inp, r] :
         std::array<std::pair<TextInputState*, SkRect>, 5>{{{&dl_input_, dl_rect_},
                                                            {&ul_input_, ul_rect_},
                                                            {&ratio_ovr_input_, ratio_ovr_rect_},
                                                            {&time_ovr_input_, time_ovr_rect_},
                                                            {&peer_input_, peer_rect_}}}) {
        if (r.contains(x, y)) {
            if (!inp->focused) {
                BlurAll();
            }
            if (HandleTextInputMouseDown(*inp, r, input_font_, x, y)) {
                return true;
            }
        }
    }
    if (seq_box_.contains(x, y)) {
        sequential_ = !sequential_;
        return true;
    }
    if (first_last_box_.contains(x, y)) {
        first_last_piece_priority_ = !first_last_piece_priority_;
        return true;
    }
    if (super_seed_box_.contains(x, y)) {
        super_seeding_ = !super_seeding_;
        return true;
    }
    if (add_peer_btn_.contains(x, y)) {
        auto ep = ParseEndpointText(peer_input_.text);
        if (!ep.has_value()) {
            error_text_ = "Invalid ip:port";
            return true;
        }
        error_text_.clear();
        TorrentOptionsSubmission sub;
        sub.torrent_id = torrent_id_;
        sub.manual_peer = *ep;
        submission_ = std::move(sub);
        peer_input_.SetText({});
        return true;
    }
    if (tracker_rect_.contains(x, y)) {
        if (!tracker_input_.focused) {
            BlurAll();
        }
        (void)HandleTextInputMouseDown(tracker_input_, tracker_rect_, input_font_, x, y);
        return true;
    }
    if (add_tracker_btn_.contains(x, y) && !tracker_input_.text.empty()) {
        std::string_view sv = tracker_input_.text;
        while (!sv.empty()) {
            const auto pos = sv.find_first_not_of(" \t\r\n,;");
            if (pos == std::string_view::npos) {
                break;
            }
            sv.remove_prefix(pos);
            const auto end = sv.find_first_of(" \t\r\n,;");
            const std::string_view tok = (end == std::string_view::npos) ? sv : sv.substr(0U, end);
            if (!tok.empty() && std::ranges::find(trackers_, tok) == trackers_.end()) {
                trackers_.emplace_back(tok);
            }
            if (end == std::string_view::npos) {
                break;
            }
            sv.remove_prefix(end);
        }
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
        if (!webseed_input_.focused) {
            BlurAll();
        }
        (void)HandleTextInputMouseDown(webseed_input_, webseed_rect_, input_font_, x, y);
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
        if (list_scroll_.BeginScrollbarDrag(
                ScrollState::ScrollbarTrackRect(UiRect{list_rect_.left(), list_rect_.top(),
                                                       list_rect_.width(), list_rect_.height()}),
                x, y)) {
            return true;
        }
        constexpr float kRowH = 22.0F;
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
    BlurAll();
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
    if (is_batch_) {
        sub.is_batch = true;
        sub.batch_ids = batch_ids_;
        if (!dl_input_.text.empty()) {
            sub.batch_download_limit_bps = ParseUintOr(dl_input_.text, 0) * 1024ULL;
        }
        if (!ul_input_.text.empty()) {
            sub.batch_upload_limit_bps = ParseUintOr(ul_input_.text, 0) * 1024ULL;
        }
        if (!ratio_ovr_input_.text.empty()) {
            try {
                sub.batch_seed_ratio_override = std::stod(ratio_ovr_input_.text);
            } catch (...) {
            }
        }
        if (!time_ovr_input_.text.empty()) {
            try {
                sub.batch_seed_time_override_minutes =
                    static_cast<std::int32_t>(std::stoi(time_ovr_input_.text));
            } catch (...) {
            }
        }
        submission_ = std::move(sub);
        if (close_after) {
            Close();
        }
        return;
    }
    sub.torrent_id = torrent_id_;
    sub.sequential = sequential_;
    sub.first_last_piece_priority = first_last_piece_priority_;
    sub.super_seeding = super_seeding_;
    if (completion_mode_ != initial_completion_mode_) {
        sub.completion_mode_override = completion_mode_;
    }
    sub.download_limit_bps = ParseUintOr(dl_input_.text, 0) * 1024ULL;
    sub.upload_limit_bps = ParseUintOr(ul_input_.text, 0) * 1024ULL;
    try {
        sub.seed_ratio_override =
            ratio_ovr_input_.text.empty() ? -1.0 : std::stod(ratio_ovr_input_.text);
    } catch (...) {
        sub.seed_ratio_override = -1.0;
    }
    try {
        sub.seed_time_override_minutes =
            time_ovr_input_.text.empty()
                ? -1
                : static_cast<std::int32_t>(std::stoi(time_ovr_input_.text));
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

bool TorrentOptionsDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                                     const std::function<std::string()>& get_clipboard,
                                     const std::function<void(std::string_view)>& set_clipboard) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (completion_dropdown_.open) {
            completion_dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        if (peer_input_.focused && !peer_input_.text.empty()) {
            return OnMouseDown(add_peer_btn_.centerX(), add_peer_btn_.centerY());
        }
        if (tracker_input_.focused && !tracker_input_.text.empty()) {
            return OnMouseDown(add_tracker_btn_.centerX(), add_tracker_btn_.centerY());
        }
        if (webseed_input_.focused && !webseed_input_.text.empty()) {
            return OnMouseDown(add_webseed_btn_.centerX(), add_webseed_btn_.centerY());
        }
        TrySave(true);
        return true;
    }
    if (vk == VK_TAB) {
        if (active_tab_ == Tab::Limits) {
            std::vector<TextInputState*> inputs{&dl_input_, &ul_input_, &ratio_ovr_input_,
                                                &time_ovr_input_};
            if (!is_batch_) {
                inputs.push_back(&peer_input_);
            }
            CycleTextInputFocus(inputs, shift);
        } else if (active_tab_ == Tab::Trackers) {
            const std::array<TextInputState*, 1> inputs{&tracker_input_};
            CycleTextInputFocus(inputs, shift);
        } else {
            const std::array<TextInputState*, 1> inputs{&webseed_input_};
            CycleTextInputFocus(inputs, shift);
        }
        return true;
    }
    TextInputState* active = FocusedInput();
    if (active == nullptr) {
        return true;
    }
    (void)HandleTextInputKey(*active, vk, ctrl, shift,
                             TextInputKeyCallbacks{get_clipboard, set_clipboard});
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

bool TorrentOptionsDialog::StepAnimation(float, bool) noexcept { return false; }

bool TorrentOptionsDialog::IsAnimating() const noexcept { return false; }

std::optional<TorrentOptionsSubmission> TorrentOptionsDialog::TakeSubmission() {
    auto out = std::move(submission_);
    submission_.reset();
    return out;
}

TextInputState* TorrentOptionsDialog::FocusedInput() noexcept {
    for (TextInputState* in : {&dl_input_, &ul_input_, &ratio_ovr_input_, &time_ovr_input_,
                               &peer_input_, &tracker_input_, &webseed_input_}) {
        if (in->focused) {
            return in;
        }
    }
    return nullptr;
}

} // namespace harbour
