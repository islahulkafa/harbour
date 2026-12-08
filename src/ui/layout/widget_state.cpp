#include "ui/layout/widget_state.hpp"

#include "ui/layout/animation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace harbour {

namespace {

void AppendUtf8(std::string& dst, std::uint32_t cp) {
    if (cp <= 0x7FU) {
        dst.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        dst.push_back(static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU)));
        dst.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        dst.push_back(static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU)));
        dst.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        dst.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0x10FFFFU) {
        dst.push_back(static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U)));
        dst.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        dst.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        dst.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

[[nodiscard]] bool IsUtf8Continuation(unsigned char byte) noexcept {
    return (byte & 0xC0U) == 0x80U;
}

} // namespace

void TextInputState::SetText(std::string value) {
    text = std::move(value);
    cursor = text.size();
    anchor = cursor;
}

void TextInputState::Focus(bool select_all) noexcept {
    focused = true;
    if (select_all) {
        SelectAll();
    }
}

void TextInputState::Blur() noexcept {
    focused = false;
    anchor = cursor;
}

std::pair<std::size_t, std::size_t> TextInputState::SelectionRange() const noexcept {
    return {std::min(cursor, anchor), std::max(cursor, anchor)};
}

std::string_view TextInputState::SelectedText() const noexcept {
    const auto [lo, hi] = SelectionRange();
    if (lo == hi || hi > text.size()) {
        return {};
    }
    return std::string_view(text).substr(lo, hi - lo);
}

void TextInputState::SelectAll() noexcept {
    anchor = 0;
    cursor = text.size();
}

void TextInputState::DeleteSelection() {
    const auto [lo, hi] = SelectionRange();
    if (lo == hi) {
        return;
    }
    text.erase(lo, hi - lo);
    cursor = lo;
    anchor = lo;
}

void TextInputState::InsertText(std::string_view utf8) {
    if (HasSelection()) {
        DeleteSelection();
    }
    std::string filtered;
    filtered.reserve(utf8.size());
    for (unsigned char ch : utf8) {
        if (ch >= 0x20U && ch != 0x7FU) {
            filtered.push_back(static_cast<char>(ch));
        }
    }
    text.insert(cursor, filtered);
    cursor += filtered.size();
    anchor = cursor;
}

void TextInputState::InsertChar(std::uint32_t codepoint) {
    if (codepoint < 0x20U || codepoint == 0x7FU) {
        return;
    }
    if (HasSelection()) {
        DeleteSelection();
    }
    std::string encoded;
    AppendUtf8(encoded, codepoint);
    text.insert(cursor, encoded);
    cursor += encoded.size();
    anchor = cursor;
}

void TextInputState::Backspace() {
    if (HasSelection()) {
        DeleteSelection();
        return;
    }
    if (cursor == 0) {
        return;
    }
    std::size_t prev = cursor - 1U;
    while (prev > 0 && IsUtf8Continuation(static_cast<unsigned char>(text[prev]))) {
        --prev;
    }
    text.erase(prev, cursor - prev);
    cursor = prev;
    anchor = cursor;
}

void TextInputState::DeleteForward() {
    if (HasSelection()) {
        DeleteSelection();
        return;
    }
    if (cursor >= text.size()) {
        return;
    }
    std::size_t next = cursor + 1U;
    while (next < text.size() && IsUtf8Continuation(static_cast<unsigned char>(text[next]))) {
        ++next;
    }
    text.erase(cursor, next - cursor);
    anchor = cursor;
}

void TextInputState::MoveLeft(bool extend_selection) noexcept {
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().first;
        anchor = cursor;
        return;
    }
    if (cursor > 0) {
        --cursor;
        while (cursor > 0 && IsUtf8Continuation(static_cast<unsigned char>(text[cursor]))) {
            --cursor;
        }
    }
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveRight(bool extend_selection) noexcept {
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().second;
        anchor = cursor;
        return;
    }
    if (cursor < text.size()) {
        ++cursor;
        while (cursor < text.size() &&
               IsUtf8Continuation(static_cast<unsigned char>(text[cursor]))) {
            ++cursor;
        }
    }
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveHome(bool extend_selection) noexcept {
    cursor = 0;
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveEnd(bool extend_selection) noexcept {
    cursor = text.size();
    if (!extend_selection) {
        anchor = cursor;
    }
}

void ScrollState::SetBounds(float content_h, float viewport_h) noexcept {
    content_height = std::max(0.0F, content_h);
    viewport_height = std::max(0.0F, viewport_h);
    Clamp();
}

void ScrollState::ScrollBy(float delta_y) noexcept {
    offset_y += delta_y;
    target_offset_y = offset_y;
    Clamp();
}

void ScrollState::SmoothScrollBy(float delta_y, bool animate) noexcept {
    ScrollToSmooth(target_offset_y + delta_y, animate);
}

void ScrollState::ScrollToSmooth(float y, bool animate) noexcept {
    target_offset_y = std::clamp(y, 0.0F, MaxScroll());
    if (!animate) {
        offset_y = target_offset_y;
    }
}

bool ScrollState::StepAnimation(float dt_sec, bool animate) noexcept {
    Clamp();
    const float diff = target_offset_y - offset_y;
    if (std::abs(diff) <= 0.25F) {
        offset_y = target_offset_y;
        return false;
    }
    if (!animate) {
        offset_y = target_offset_y;
        return false;
    }
    const float clamped_dt = std::clamp(dt_sec, 0.0F, 0.05F);
    if (clamped_dt <= 0.0F) {
        return true;
    }
    const float alpha = 1.0F - std::exp(-AnimTiming::kGlideLambda * clamped_dt);
    offset_y += diff * alpha;
    if (std::abs(target_offset_y - offset_y) <= 0.25F) {
        offset_y = target_offset_y;
        return false;
    }
    return true;
}

void ScrollState::Clamp() noexcept {
    const float max_s = MaxScroll();
    offset_y = std::clamp(offset_y, 0.0F, max_s);
    target_offset_y = std::clamp(target_offset_y, 0.0F, max_s);
}

bool ScrollState::IsAnimating() const noexcept {
    return std::abs(target_offset_y - offset_y) > 0.25F;
}

float ScrollState::MaxScroll() const noexcept {
    return std::max(0.0F, content_height - viewport_height);
}

UiRect ScrollState::ScrollbarThumbRect(UiRect track) const noexcept {
    if (content_height <= viewport_height || viewport_height <= 0.0F || track.h <= 0.0F) {
        return {};
    }
    const float visible_ratio = std::clamp(viewport_height / content_height, 0.05F, 1.0F);
    const float thumb_h = std::max(24.0F, track.h * visible_ratio);
    const float max_s = MaxScroll();
    const float scroll_ratio = max_s > 0.0F ? (offset_y / max_s) : 0.0F;
    const float thumb_y = track.y + scroll_ratio * std::max(0.0F, track.h - thumb_h);
    return UiRect{track.x, thumb_y, track.w, thumb_h};
}

void SplitPaneState::BeginDrag(float pointer_y) noexcept {
    dragging = true;
    drag_start_y = pointer_y;
    drag_start_height = bottom_height;
}

void SplitPaneState::UpdateDrag(float pointer_y, float total_available_height) noexcept {
    if (!dragging) {
        return;
    }
    const float dy = drag_start_y - pointer_y;
    const float max_allowed =
        std::min(max_bottom_height, std::max(min_bottom_height, total_available_height - 140.0F));
    bottom_height = std::clamp(drag_start_height + dy, min_bottom_height, max_allowed);
}

void SplitPaneState::EndDrag() noexcept { dragging = false; }

std::string FormatBytes(std::uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double val = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    char buf[64]{};
    if (unit == 0) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f %s", val, kUnits[unit]);
    }
    return buf;
}

std::string FormatSpeed(std::uint64_t bytes_per_sec) {
    if (bytes_per_sec == 0) {
        return "0 B/s";
    }
    return FormatBytes(bytes_per_sec) + "/s";
}

std::string FormatEta(std::uint64_t seconds) {
    if (seconds == 0 || seconds >= 3600000ULL) {
        return "--";
    }
    const std::uint64_t hrs = seconds / 3600ULL;
    const std::uint64_t mins = (seconds % 3600ULL) / 60ULL;
    const std::uint64_t secs = seconds % 60ULL;
    char buf[64]{};
    if (hrs > 0) {
        std::snprintf(buf, sizeof(buf), "%lluh %02llum", static_cast<unsigned long long>(hrs),
                      static_cast<unsigned long long>(mins));
    } else if (mins > 0) {
        std::snprintf(buf, sizeof(buf), "%llum %02llus", static_cast<unsigned long long>(mins),
                      static_cast<unsigned long long>(secs));
    } else {
        std::snprintf(buf, sizeof(buf), "%llus", static_cast<unsigned long long>(secs));
    }
    return buf;
}

std::string FormatDiskCacheMetric(std::uint64_t hits, std::uint64_t misses,
                                  std::size_t cache_bytes) {
    const std::uint64_t total = hits + misses;
    if (total == 0ULL && cache_bytes == 0U) {
        return "Cache: -";
    }
    if (total == 0ULL) {
        return "Cache: - (" + FormatBytes(cache_bytes) + ")";
    }
    const unsigned pct = static_cast<unsigned>((hits * 100ULL + total / 2ULL) / total);
    return "Cache: " + std::to_string(pct) + "% (" + FormatBytes(cache_bytes) + ")";
}

std::string FormatSelectionSummary(std::size_t count, std::uint64_t total_bytes) {
    if (count <= 1U) {
        return {};
    }
    return std::to_string(count) + " selected (" + FormatBytes(total_bytes) + ")";
}

std::string JoinSelectedStrings(std::span<const std::string_view> items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].empty()) {
            continue;
        }
        if (!out.empty()) {
            out.append("\r\n");
        }
        out.append(items[i]);
    }
    return out;
}

BatchTorrentOptionsInit
ComputeBatchTorrentOptionsInit(std::span<const BatchTorrentOptionValues> items) {
    BatchTorrentOptionsInit out;
    if (items.empty()) {
        return out;
    }
    bool same_dl = true;
    bool same_ul = true;
    bool same_ratio = true;
    bool same_time = true;
    const auto& first = items[0];
    for (std::size_t i = 1; i < items.size(); ++i) {
        if (items[i].download_limit_bps != first.download_limit_bps) {
            same_dl = false;
        }
        if (items[i].upload_limit_bps != first.upload_limit_bps) {
            same_ul = false;
        }
        if (std::abs(items[i].seed_ratio_override - first.seed_ratio_override) > 1e-6) {
            same_ratio = false;
        }
        if (items[i].seed_time_override_minutes != first.seed_time_override_minutes) {
            same_time = false;
        }
    }
    if (same_dl) {
        out.download_limit_bps = first.download_limit_bps;
    }
    if (same_ul) {
        out.upload_limit_bps = first.upload_limit_bps;
    }
    if (same_ratio) {
        out.seed_ratio_override = first.seed_ratio_override;
    }
    if (same_time) {
        out.seed_time_override_minutes = first.seed_time_override_minutes;
    }
    return out;
}

void DropdownState::Close() noexcept {
    open = false;
    popup_rect = {};
    item_rects.clear();
}

std::optional<std::size_t> DropdownState::HitTestItem(float x, float y) const noexcept {
    if (!open) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < item_rects.size(); ++i) {
        if (item_rects[i].Contains(x, y)) {
            return i;
        }
    }
    return std::nullopt;
}

void LayoutDropdownPopup(DropdownState& state, UiRect trigger, float window_w, float window_h,
                         float item_h, float min_w) noexcept {
    state.trigger_rect = trigger;
    state.item_rects.clear();
    if (state.options.empty()) {
        state.open = false;
        state.popup_rect = {};
        return;
    }
    const float w = std::max(trigger.w, min_w);
    const float h = static_cast<float>(state.options.size()) * item_h;
    float x = trigger.x;
    if (x + w > window_w - 6.0F) {
        x = std::max(6.0F, window_w - w - 6.0F);
    }
    float y = trigger.y + trigger.h + 2.0F;
    if (y + h > window_h - 6.0F) {
        const float above_y = trigger.y - h - 2.0F;
        if (above_y >= 6.0F) {
            y = above_y;
        } else {
            y = std::max(6.0F, window_h - h - 6.0F);
        }
    }
    state.popup_rect = UiRect{x, y, w, h};
    state.item_rects.reserve(state.options.size());
    for (std::size_t i = 0; i < state.options.size(); ++i) {
        state.item_rects.push_back(UiRect{x, y + static_cast<float>(i) * item_h, w, item_h});
    }
    state.open = true;
}

UiRect ComputeDialogBodyRect(float win_w, float win_h) noexcept {
    const float w = std::max(40.0F, win_w - 2.0F * DialogMetrics::kMargin);
    const float h =
        std::max(40.0F, win_h - DialogMetrics::kMargin - DialogMetrics::kFooterH - 8.0F);
    return UiRect{DialogMetrics::kMargin, DialogMetrics::kMargin, w, h};
}

std::pair<UiRect, UiRect> ComputeDialogFooterButtons(float win_w, float win_h, float primary_w,
                                                     float cancel_w) noexcept {
    const float btn_y = win_h - DialogMetrics::kFooterH +
                        (DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F;
    const float primary_x = win_w - DialogMetrics::kMargin - primary_w;
    const float cancel_x = primary_x - 8.0F - cancel_w;
    return {UiRect{cancel_x, btn_y, cancel_w, DialogMetrics::kButtonH},
            UiRect{primary_x, btn_y, primary_w, DialogMetrics::kButtonH}};
}

bool CycleTextInputFocus(std::span<TextInputState* const> inputs, bool reverse) noexcept {
    if (inputs.empty()) {
        return false;
    }
    std::optional<std::size_t> cur;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i] != nullptr && inputs[i]->focused) {
            cur = i;
            break;
        }
    }
    const std::size_t n = inputs.size();
    std::size_t next = 0U;
    if (cur.has_value()) {
        next = reverse ? ((*cur + n - 1U) % n) : ((*cur + 1U) % n);
    } else {
        next = reverse ? (n - 1U) : 0U;
    }
    for (TextInputState* inp : inputs) {
        if (inp != nullptr) {
            inp->Blur();
        }
    }
    if (inputs[next] != nullptr) {
        inputs[next]->Focus(true);
        return true;
    }
    return false;
}

} // namespace harbour
