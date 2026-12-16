#include "ui/dialogs/statistics_dialog.hpp"

#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <format>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

void StatisticsDialog::Open() noexcept {
    open_ = true;
    close_hovered_ = false;
    reset_hovered_ = false;
    reset_requested_ = false;
}

bool StatisticsDialog::TakeResetRequested() noexcept {
    const bool r = reset_requested_;
    reset_requested_ = false;
    return r;
}

void StatisticsDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                            const ThemePalette& palette, const SessionSnapshot* snap) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    const GlobalStatsSnapshot gs = snap != nullptr ? snap->global_stats : GlobalStatsSnapshot{};
    const DiskStats ds = snap != nullptr ? snap->disk_stats : DiskStats{};

    const float top_h = 158.0F;
    const SkRect user_box = SkRect::MakeXYWH(body.left(), body.top(), body.width(), top_h);
    DrawGroupBox(canvas, user_box, "User Statistics", fonts.body, palette);

    const float col_w = std::max(140.0F, (user_box.width() - 36.0F) * 0.5F);
    auto draw_kv = [&](float x, float y, std::string_view k, std::string_view v, ColorRgba v_col) {
        DrawTextBox(canvas, k, fonts.small, palette.text_muted,
                    SkRect::MakeXYWH(x, y, 124.0F, 18.0F));
        DrawTextBox(canvas, v, fonts.small, v_col,
                    SkRect::MakeXYWH(x + 126.0F, y, std::max(40.0F, col_w - 126.0F), 18.0F),
                    TextAlign::Left, true);
    };

    float uy = user_box.top() + 24.0F;
    const float lx = user_box.left() + 12.0F;
    const float rx = lx + col_w + 8.0F;

    draw_kv(lx, uy, "All-Time Download:", FormatBytes(gs.all_time_downloaded_bytes),
            palette.status_downloading);
    draw_kv(rx, uy, "Session Download:", FormatBytes(gs.session_downloaded_bytes),
            palette.status_downloading);
    uy += 22.0F;

    draw_kv(lx, uy, "All-Time Upload:", FormatBytes(gs.all_time_uploaded_bytes),
            palette.status_seeding);
    draw_kv(rx, uy, "Session Upload:", FormatBytes(gs.session_uploaded_bytes),
            palette.status_seeding);
    uy += 22.0F;

    draw_kv(lx, uy, "All-Time Ratio:",
            FormatShareRatio(gs.all_time_uploaded_bytes, gs.all_time_downloaded_bytes),
            palette.text_primary);
    draw_kv(rx, uy, "Session Ratio:",
            FormatShareRatio(gs.session_uploaded_bytes, gs.session_downloaded_bytes),
            palette.text_primary);
    uy += 22.0F;

    const std::uint64_t all_waste = gs.all_time_wasted_bytes + gs.all_time_hashfail_bytes;
    const std::uint64_t sess_waste = gs.session_wasted_bytes + gs.session_hashfail_bytes;
    draw_kv(lx, uy, "All-Time Wasted:",
            std::format("{} ({} hf)", FormatBytes(all_waste), gs.all_time_hashfail_count),
            palette.text_secondary);
    draw_kv(rx, uy, "Session Wasted:",
            std::format("{} ({} hf)", FormatBytes(sess_waste), gs.session_hashfail_count),
            palette.text_secondary);
    uy += 22.0F;

    draw_kv(lx, uy, "Sessions Recorded:", std::to_string(gs.session_count), palette.text_secondary);
    draw_kv(rx, uy, "Active Speed:",
            FormatSpeed(static_cast<std::uint64_t>(
                std::max(0.0, snap != nullptr ? snap->total_download_bps : 0.0))) +
                " / " +
                FormatSpeed(static_cast<std::uint64_t>(
                    std::max(0.0, snap != nullptr ? snap->total_upload_bps : 0.0))),
            palette.text_primary);

    const SkRect cache_box =
        SkRect::MakeLTRB(body.left(), user_box.bottom() + 10.0F, body.right(), body.bottom());
    DrawGroupBox(canvas, cache_box, "Cache & Swarm Health", fonts.body, palette);

    float cy = cache_box.top() + 24.0F;
    const std::uint64_t total_reads = ds.cache_hits + ds.cache_misses;
    const std::string hit_pct =
        total_reads > 0ULL
            ? std::format("{}% ({} / {})",
                          (ds.cache_hits * 100ULL + total_reads / 2ULL) / total_reads,
                          ds.cache_hits, total_reads)
            : std::string("-");
    draw_kv(lx, cy, "Cache Hit Rate:", hit_pct, palette.text_primary);
    draw_kv(rx, cy, "Cache Memory:", FormatBytes(ds.cache_bytes_used), palette.text_primary);
    cy += 22.0F;

    draw_kv(lx, cy, "Read-Ahead Blocks:", std::to_string(ds.read_ahead_blocks),
            palette.text_secondary);
    draw_kv(rx, cy, "Zero-Readback Verify:", std::to_string(ds.zero_readback_verifies),
            palette.text_secondary);
    cy += 22.0F;

    draw_kv(lx, cy, "Coalesced Writes:",
            std::format("{} blks / {} calls", ds.coalesced_blocks_written, ds.write_syscalls),
            palette.text_secondary);
    draw_kv(rx, cy, "Peer Transports:",
            std::format("TCP {} / uTP {} / SOCKS5 {}", gs.tcp_peers, gs.utp_peers, gs.socks5_peers),
            palette.text_primary);
    cy += 22.0F;

    const std::size_t dht_total = snap != nullptr ? snap->dht_nodes : 0U;
    const std::size_t dht_v4 = snap != nullptr ? snap->dht_nodes_v4 : 0U;
    const std::size_t dht_v6 = snap != nullptr ? snap->dht_nodes_v6 : 0U;
    draw_kv(lx, cy, "DHT Nodes:", std::format("{} (v4: {} / v6: {})", dht_total, dht_v4, dht_v6),
            palette.text_secondary);
    draw_kv(rx, cy, "IP Filter Blocked:",
            std::to_string(snap != nullptr ? snap->ip_filter_blocked_count : 0ULL),
            palette.text_secondary);
    cy += 22.0F;

    draw_kv(lx, cy,
            "Peer Families:", std::format("IPv4 {} / IPv6 {}", gs.ipv4_peers, gs.ipv6_peers),
            palette.text_primary);

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);
    const auto [_, close_r] = ComputeDialogFooterButtons(win_w, win_h, 88.0F, 0.0F);
    close_btn_ = ToSkRect(close_r);
    reset_btn_ = SkRect::MakeXYWH(DialogMetrics::kMargin, close_btn_.top(),
                                  confirm_reset_ ? 128.0F : 116.0F, close_btn_.height());
    DrawToolbarButton(canvas, reset_btn_, confirm_reset_ ? "Confirm Reset?" : "Reset All-Time",
                      fonts.body, palette, reset_hovered_, false, true, false, confirm_reset_);
    DrawToolbarButton(canvas, close_btn_, "Close", fonts.body, palette, close_hovered_, false, true,
                      true);
}

bool StatisticsDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    const bool ch = close_btn_.contains(x, y);
    const bool rh = reset_btn_.contains(x, y);
    if (ch != close_hovered_ || rh != reset_hovered_) {
        close_hovered_ = ch;
        reset_hovered_ = rh;
        return true;
    }
    return false;
}

bool StatisticsDialog::OnMouseDown(float x, float y) {
    if (!open_) {
        return false;
    }
    if (reset_btn_.contains(x, y)) {
        if (!confirm_reset_) {
            confirm_reset_ = true;
        } else {
            confirm_reset_ = false;
            reset_requested_ = true;
        }
        return true;
    }
    if (confirm_reset_) {
        confirm_reset_ = false;
        if (close_btn_.contains(x, y)) {
            Close();
        }
        return true;
    }
    if (close_btn_.contains(x, y)) {
        Close();
        return true;
    }
    return false;
}

bool StatisticsDialog::OnKeyDown(std::uint32_t vk) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE || vk == VK_RETURN) {
        Close();
        return true;
    }
    return false;
}

CursorShape StatisticsDialog::CursorForPoint(float x, float y) const noexcept {
    if (open_ && (close_btn_.contains(x, y) || reset_btn_.contains(x, y))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

} // namespace harbour
