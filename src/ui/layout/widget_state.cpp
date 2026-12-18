#include "ui/layout/widget_state.hpp"

#include "ui/layout/animation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace harbour {

namespace {

constexpr std::size_t kMaxUndoSnapshots = 64;
constexpr std::uint32_t kVkBack = 0x08U;
constexpr std::uint32_t kVkEnd = 0x23U;
constexpr std::uint32_t kVkHome = 0x24U;
constexpr std::uint32_t kVkLeft = 0x25U;
constexpr std::uint32_t kVkRight = 0x27U;
constexpr std::uint32_t kVkDelete = 0x2EU;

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

[[nodiscard]] std::size_t StepCodepointLeft(std::string_view text, std::size_t pos) noexcept {
    if (pos == 0 || text.empty()) {
        return 0;
    }
    std::size_t p = std::min(pos, text.size()) - 1U;
    while (p > 0 && IsUtf8Continuation(static_cast<unsigned char>(text[p]))) {
        --p;
    }
    return p;
}

[[nodiscard]] std::size_t StepCodepointRight(std::string_view text, std::size_t pos) noexcept {
    if (pos >= text.size()) {
        return text.size();
    }
    std::size_t p = pos + 1U;
    while (p < text.size() && IsUtf8Continuation(static_cast<unsigned char>(text[p]))) {
        ++p;
    }
    return p;
}

enum class CharClass : std::uint8_t { Space, Word, Punct };

[[nodiscard]] CharClass ClassifyByte(unsigned char ch) noexcept {
    if (ch <= 0x20U || std::isspace(ch) != 0) {
        return CharClass::Space;
    }
    if (ch >= 0x80U || std::isalnum(ch) != 0 || ch == '_') {
        return CharClass::Word;
    }
    return CharClass::Punct;
}

[[nodiscard]] std::size_t PrevWordBoundary(std::string_view text, std::size_t pos) noexcept {
    std::size_t p = std::min(pos, text.size());
    while (p > 0 && ClassifyByte(static_cast<unsigned char>(text[StepCodepointLeft(text, p)])) ==
                        CharClass::Space) {
        p = StepCodepointLeft(text, p);
    }
    if (p == 0) {
        return 0;
    }
    const CharClass target =
        ClassifyByte(static_cast<unsigned char>(text[StepCodepointLeft(text, p)]));
    while (p > 0) {
        const std::size_t prev = StepCodepointLeft(text, p);
        if (ClassifyByte(static_cast<unsigned char>(text[prev])) != target) {
            break;
        }
        p = prev;
    }
    return p;
}

[[nodiscard]] std::size_t NextWordBoundary(std::string_view text, std::size_t pos) noexcept {
    std::size_t p = std::min(pos, text.size());
    if (p >= text.size()) {
        return text.size();
    }
    const CharClass initial = ClassifyByte(static_cast<unsigned char>(text[p]));
    if (initial != CharClass::Space) {
        while (p < text.size() && ClassifyByte(static_cast<unsigned char>(text[p])) == initial) {
            p = StepCodepointRight(text, p);
        }
    }
    while (p < text.size() &&
           ClassifyByte(static_cast<unsigned char>(text[p])) == CharClass::Space) {
        p = StepCodepointRight(text, p);
    }
    return p;
}

} // namespace

void TextInputState::SetText(std::string value) {
    text = std::move(value);
    cursor = text.size();
    anchor = cursor;
    scroll_x = 0.0F;
    ClearHistory();
}

void TextInputState::Focus(bool select_all) noexcept {
    focused = true;
    if (select_all) {
        SelectAll();
    }
}

void TextInputState::Blur() noexcept {
    focused = false;
    mouse_selecting = false;
    scroll_x = 0.0F;
    anchor = cursor;
    last_edit_group = EditGroup::None;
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

void TextInputState::SelectWordAt(std::size_t byte_pos) noexcept {
    if (text.empty()) {
        anchor = 0;
        cursor = 0;
        return;
    }
    std::size_t p = std::min(byte_pos, text.size());
    if (p == text.size()) {
        p = StepCodepointLeft(text, p);
    } else {
        while (p > 0 && IsUtf8Continuation(static_cast<unsigned char>(text[p]))) {
            --p;
        }
    }
    const CharClass target = ClassifyByte(static_cast<unsigned char>(text[p]));
    std::size_t lo = p;
    while (lo > 0) {
        const std::size_t prev = StepCodepointLeft(text, lo);
        if (ClassifyByte(static_cast<unsigned char>(text[prev])) != target) {
            break;
        }
        lo = prev;
    }
    std::size_t hi = StepCodepointRight(text, p);
    while (hi < text.size() && ClassifyByte(static_cast<unsigned char>(text[hi])) == target) {
        hi = StepCodepointRight(text, hi);
    }
    anchor = lo;
    cursor = hi;
}

void TextInputState::ClearHistory() noexcept {
    undo_stack.clear();
    redo_stack.clear();
    last_edit_group = EditGroup::None;
}

void TextInputState::RecordUndo(EditGroup group) {
    redo_stack.clear();
    if (group != EditGroup::Replace && group == last_edit_group && !undo_stack.empty()) {
        return;
    }
    if (undo_stack.size() >= kMaxUndoSnapshots) {
        undo_stack.erase(undo_stack.begin());
    }
    undo_stack.push_back(UndoSnapshot{text, cursor, anchor});
    last_edit_group = group;
}

bool TextInputState::Undo() {
    if (undo_stack.empty()) {
        return false;
    }
    redo_stack.push_back(UndoSnapshot{text, cursor, anchor});
    auto snap = std::move(undo_stack.back());
    undo_stack.pop_back();
    text = std::move(snap.text);
    cursor = std::min(snap.cursor, text.size());
    anchor = std::min(snap.anchor, text.size());
    last_edit_group = EditGroup::None;
    return true;
}

bool TextInputState::Redo() {
    if (redo_stack.empty()) {
        return false;
    }
    undo_stack.push_back(UndoSnapshot{text, cursor, anchor});
    auto snap = std::move(redo_stack.back());
    redo_stack.pop_back();
    text = std::move(snap.text);
    cursor = std::min(snap.cursor, text.size());
    anchor = std::min(snap.anchor, text.size());
    last_edit_group = EditGroup::None;
    return true;
}

void TextInputState::DeleteSelection() {
    const auto [lo, hi] = SelectionRange();
    if (lo == hi) {
        return;
    }
    RecordUndo(EditGroup::Replace);
    text.erase(lo, hi - lo);
    cursor = lo;
    anchor = lo;
}

void TextInputState::InsertText(std::string_view utf8) {
    std::string filtered;
    filtered.reserve(utf8.size());
    for (unsigned char ch : utf8) {
        if (ch >= 0x20U && ch != 0x7FU) {
            filtered.push_back(static_cast<char>(ch));
        }
    }
    if (filtered.empty() && !HasSelection()) {
        return;
    }
    RecordUndo(EditGroup::Replace);
    if (HasSelection()) {
        const auto [lo, hi] = SelectionRange();
        text.erase(lo, hi - lo);
        cursor = lo;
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
        RecordUndo(EditGroup::Replace);
        const auto [lo, hi] = SelectionRange();
        text.erase(lo, hi - lo);
        cursor = lo;
    } else {
        RecordUndo(EditGroup::Insert);
    }
    std::string encoded;
    AppendUtf8(encoded, codepoint);
    text.insert(cursor, encoded);
    cursor += encoded.size();
    anchor = cursor;
    if (codepoint == 0x20U || codepoint == '\t') {
        last_edit_group = EditGroup::None;
    }
}

void TextInputState::Backspace() {
    if (HasSelection()) {
        DeleteSelection();
        return;
    }
    if (cursor == 0) {
        return;
    }
    RecordUndo(EditGroup::Delete);
    const std::size_t prev = StepCodepointLeft(text, cursor);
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
    RecordUndo(EditGroup::Delete);
    const std::size_t next = StepCodepointRight(text, cursor);
    text.erase(cursor, next - cursor);
    anchor = cursor;
}

void TextInputState::DeleteWordBackward() {
    if (HasSelection()) {
        DeleteSelection();
        return;
    }
    if (cursor == 0) {
        return;
    }
    RecordUndo(EditGroup::Replace);
    const std::size_t prev = PrevWordBoundary(text, cursor);
    text.erase(prev, cursor - prev);
    cursor = prev;
    anchor = cursor;
}

void TextInputState::DeleteWordForward() {
    if (HasSelection()) {
        DeleteSelection();
        return;
    }
    if (cursor >= text.size()) {
        return;
    }
    RecordUndo(EditGroup::Replace);
    const std::size_t next = NextWordBoundary(text, cursor);
    text.erase(cursor, next - cursor);
    anchor = cursor;
}

void TextInputState::MoveLeft(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().first;
        anchor = cursor;
        return;
    }
    cursor = StepCodepointLeft(text, cursor);
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveRight(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().second;
        anchor = cursor;
        return;
    }
    cursor = StepCodepointRight(text, cursor);
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveWordLeft(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().first;
        anchor = cursor;
        return;
    }
    cursor = PrevWordBoundary(text, cursor);
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveWordRight(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    if (!extend_selection && HasSelection()) {
        cursor = SelectionRange().second;
        anchor = cursor;
        return;
    }
    cursor = NextWordBoundary(text, cursor);
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveHome(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    cursor = 0;
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::MoveEnd(bool extend_selection) noexcept {
    last_edit_group = EditGroup::None;
    cursor = text.size();
    if (!extend_selection) {
        anchor = cursor;
    }
}

void TextInputState::EnsureCursorVisible(float cursor_px, float viewport_w, float margin) noexcept {
    if (viewport_w <= 0.0F) {
        scroll_x = 0.0F;
        return;
    }
    const float safe_margin = std::min(margin, viewport_w * 0.25F);
    if (cursor_px - scroll_x > viewport_w - safe_margin) {
        scroll_x = cursor_px - (viewport_w - safe_margin);
    } else if (cursor_px - scroll_x < safe_margin) {
        scroll_x = cursor_px - safe_margin;
    }
    scroll_x = std::max(0.0F, scroll_x);
}

std::uint8_t TextInputState::RegisterClick(float x, float y) noexcept {
    const auto now = std::chrono::steady_clock::now();
    const bool within_time =
        click_streak > 0 &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click_at).count() <= 450;
    const bool within_dist =
        std::abs(x - last_click_x) <= 4.0F && std::abs(y - last_click_y) <= 4.0F;
    if (within_time && within_dist) {
        click_streak = static_cast<std::uint8_t>((click_streak % 3U) + 1U);
    } else {
        click_streak = 1U;
    }
    last_click_at = now;
    last_click_x = x;
    last_click_y = y;
    return click_streak;
}

bool HandleTextInputKey(TextInputState& input, std::uint32_t vk, bool ctrl, bool shift,
                        const TextInputKeyCallbacks& cb, bool* out_modified) {
    auto set_mod = [&](bool changed) {
        if (out_modified != nullptr) {
            *out_modified = changed;
        }
    };
    if (ctrl && vk == 'Z') {
        const bool changed = shift ? input.Redo() : input.Undo();
        set_mod(changed);
        return true;
    }
    if (ctrl && vk == 'Y') {
        set_mod(input.Redo());
        return true;
    }
    if (ctrl && vk == 'A') {
        input.SelectAll();
        set_mod(false);
        return true;
    }
    if (ctrl && vk == 'C') {
        if (input.HasSelection() && cb.set_clipboard) {
            cb.set_clipboard(input.SelectedText());
        }
        set_mod(false);
        return true;
    }
    if (ctrl && vk == 'X') {
        if (input.HasSelection()) {
            if (cb.set_clipboard) {
                cb.set_clipboard(input.SelectedText());
            }
            input.DeleteSelection();
            set_mod(true);
        } else {
            set_mod(false);
        }
        return true;
    }
    if (ctrl && vk == 'V') {
        if (cb.get_clipboard) {
            const std::string before = input.text;
            input.InsertText(cb.get_clipboard());
            set_mod(input.text != before);
        } else {
            set_mod(false);
        }
        return true;
    }
    if (vk == kVkBack) {
        const std::string before = input.text;
        if (ctrl) {
            input.DeleteWordBackward();
        } else {
            input.Backspace();
        }
        set_mod(input.text != before);
        return true;
    }
    if (vk == kVkDelete) {
        const std::string before = input.text;
        if (ctrl) {
            input.DeleteWordForward();
        } else {
            input.DeleteForward();
        }
        set_mod(input.text != before);
        return true;
    }
    if (vk == kVkLeft) {
        if (ctrl) {
            input.MoveWordLeft(shift);
        } else {
            input.MoveLeft(shift);
        }
        set_mod(false);
        return true;
    }
    if (vk == kVkRight) {
        if (ctrl) {
            input.MoveWordRight(shift);
        } else {
            input.MoveRight(shift);
        }
        set_mod(false);
        return true;
    }
    if (vk == kVkHome) {
        input.MoveHome(shift);
        set_mod(false);
        return true;
    }
    if (vk == kVkEnd) {
        input.MoveEnd(shift);
        set_mod(false);
        return true;
    }
    return false;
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
    const float thumb_h =
        std::min(track.h, std::max(std::min(24.0F, track.h), track.h * visible_ratio));
    const float max_s = MaxScroll();
    const float scroll_ratio = max_s > 0.0F ? (offset_y / max_s) : 0.0F;
    const float thumb_y = track.y + scroll_ratio * std::max(0.0F, track.h - thumb_h);
    return UiRect{track.x, thumb_y, track.w, thumb_h};
}

UiRect ScrollState::ScrollbarTrackRect(UiRect container, float width, float margin) noexcept {
    if (container.w <= width + margin || container.h <= margin * 2.0F) {
        return {};
    }
    return UiRect{container.x + container.w - width - margin, container.y + margin, width,
                  container.h - margin * 2.0F};
}

bool ScrollState::BeginScrollbarDrag(UiRect track, float x, float y) noexcept {
    if (MaxScroll() <= 0.0F || !track.Contains(x, y)) {
        return false;
    }
    const UiRect thumb = ScrollbarThumbRect(track);
    if (thumb.Contains(x, y)) {
        scrollbar_drag_offset = y - thumb.y;
    } else {
        scrollbar_drag_offset = thumb.h * 0.5F;
        UpdateScrollbarDrag(track, y);
    }
    scrollbar_dragging = true;
    return true;
}

bool ScrollState::UpdateScrollbarDrag(UiRect track, float y) noexcept {
    const float max_s = MaxScroll();
    if (max_s <= 0.0F || track.h <= 0.0F) {
        return false;
    }
    const UiRect thumb = ScrollbarThumbRect(track);
    const float travel = std::max(0.0F, track.h - thumb.h);
    if (travel <= 0.0F) {
        return false;
    }
    const float rel = std::clamp((y - scrollbar_drag_offset) - track.y, 0.0F, travel);
    offset_y = (rel / travel) * max_s;
    target_offset_y = offset_y;
    Clamp();
    return true;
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

TaskbarProgressSummary
ComputeTaskbarProgress(std::span<const TaskbarTorrentProgressInput> torrents) noexcept {
    TaskbarProgressSummary out;
    const bool active = std::ranges::any_of(
        torrents, [](const auto& t) { return !t.is_complete && t.is_downloading; });
    bool all_paused = !torrents.empty();
    bool any_error = false;
    double total = 0;
    double completed = 0;
    for (const auto& t : torrents) {
        any_error |= t.is_error;
        if (t.is_complete) {
            continue;
        }
        all_paused &= t.is_paused;
        if (active && t.is_paused) {
            continue;
        }
        total += static_cast<double>(t.wanted_bytes);
        completed += static_cast<double>(std::min(t.verified_bytes, t.wanted_bytes));
    }
    if (total == 0) {
        return any_error ? TaskbarProgressSummary{TaskbarProgressMode::Error, 1, 1}
                         : TaskbarProgressSummary{};
    }
    while (total >= 0x1p64) {
        total /= 2;
        completed /= 2;
    }
    out.total = static_cast<std::uint64_t>(total);
    out.completed = static_cast<std::uint64_t>(completed);
    if (any_error) {
        out.mode = TaskbarProgressMode::Error;
    } else if (active) {
        out.mode = TaskbarProgressMode::Normal;
    } else if (all_paused) {
        out.mode = TaskbarProgressMode::Paused;
    } else {
        return TaskbarProgressSummary{};
    }
    return out;
}

std::string FormatPeerFlags(const PeerFlagsInput& p) {
    std::string flags;
    if (p.am_interested) {
        flags.push_back(p.choked_by_peer ? 'd' : 'D');
    }
    if (p.peer_interested) {
        flags.push_back(p.choking_peer ? 'u' : 'U');
    }
    if (p.encrypted) {
        flags.push_back('E');
    }
    if (p.is_utp) {
        flags.push_back('P');
    }
    if (p.incoming) {
        flags.push_back('I');
    }
    if (p.snubbed) {
        flags.push_back('S');
    }
    if (p.supports_v2) {
        flags.push_back('2');
    }
    if (p.supports_holepunch) {
        flags.push_back('H');
    }
    if (p.upload_only) {
        flags.push_back('O');
    }
    return flags.empty() ? std::string("-") : flags;
}

std::string DescribePeerFlags(const PeerFlagsInput& p) {
    std::vector<std::string_view> parts;
    if (p.am_interested) {
        parts.push_back(p.choked_by_peer ? "d: Interested (choked)" : "D: Downloading");
    }
    if (p.peer_interested) {
        parts.push_back(p.choking_peer ? "u: Peer interested (choked)" : "U: Uploading");
    }
    if (p.encrypted) {
        parts.push_back("E: Encrypted (MSE)");
    }
    if (p.is_utp) {
        parts.push_back("P: uTP");
    }
    if (p.incoming) {
        parts.push_back("I: Incoming");
    }
    if (p.snubbed) {
        parts.push_back("S: Snubbed");
    }
    if (p.supports_v2) {
        parts.push_back("2: BitTorrent v2");
    }
    if (p.supports_holepunch) {
        parts.push_back("H: Holepunch (BEP 55)");
    }
    if (p.upload_only) {
        parts.push_back("O: Upload only (BEP 21)");
    }
    if (parts.empty()) {
        return "Idle peer connection";
    }
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0U) {
            out += ", ";
        }
        out += parts[i];
    }
    return out;
}

std::string FormatShareRatio(std::uint64_t uploaded, std::uint64_t downloaded) {
    if (downloaded == 0ULL) {
        return uploaded > 0ULL ? "inf" : "0.00";
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.2f",
                  static_cast<double>(uploaded) / static_cast<double>(downloaded));
    return buf;
}

void DropdownState::Close() noexcept {
    open = false;
    id = 0;
    popup_rect = {};
    scroll_y = 0.0F;
    content_height = 0.0F;
    item_rects.clear();
}

void DropdownState::ScrollBy(float delta_y) noexcept {
    const float max_s = std::max(0.0F, content_height - popup_rect.h);
    scroll_y = std::clamp(scroll_y + delta_y, 0.0F, max_s);
    item_rects.clear();
    item_rects.reserve(options.size());
    for (std::size_t i = 0; i < options.size(); ++i) {
        item_rects.push_back(UiRect{popup_rect.x,
                                    popup_rect.y + static_cast<float>(i) * item_height - scroll_y,
                                    popup_rect.w, item_height});
    }
}

std::optional<std::size_t> DropdownState::HitTestItem(float x, float y) const noexcept {
    if (!open || !popup_rect.Contains(x, y)) {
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
    state.scroll_y = 0.0F;
    state.item_height = std::max(16.0F, item_h);
    if (state.options.empty()) {
        state.open = false;
        state.popup_rect = {};
        state.content_height = 0.0F;
        return;
    }
    const float max_w = std::max(40.0F, window_w - 12.0F);
    const float w = std::min(max_w, std::max(trigger.w, min_w));
    const float full_h = static_cast<float>(state.options.size()) * state.item_height;
    const float max_h = std::max(state.item_height, window_h - 12.0F);
    const float h = std::min(full_h, max_h);
    float x = trigger.x;
    if (x + w > window_w - 6.0F) {
        x = std::max(6.0F, window_w - w - 6.0F);
    }
    float y = trigger.y + trigger.h + 2.0F;
    if (y + h > window_h - 6.0F) {
        const float space_below = std::max(0.0F, window_h - 6.0F - (trigger.y + trigger.h + 2.0F));
        const float space_above = std::max(0.0F, trigger.y - 8.0F);
        if (space_above > space_below) {
            y = std::max(6.0F, trigger.y - h - 2.0F);
        } else {
            y = std::max(6.0F, window_h - h - 6.0F);
        }
    }
    state.popup_rect = UiRect{x, y, w, h};
    state.content_height = full_h;
    if (full_h > h && state.selected_index < state.options.size()) {
        const float sel_top = static_cast<float>(state.selected_index) * state.item_height;
        const float sel_bot = sel_top + state.item_height;
        if (sel_bot > h) {
            state.scroll_y = std::min(full_h - h, sel_bot - h);
        }
    }
    state.item_rects.reserve(state.options.size());
    for (std::size_t i = 0; i < state.options.size(); ++i) {
        state.item_rects.push_back(
            UiRect{x, y + static_cast<float>(i) * state.item_height - state.scroll_y, w,
                   state.item_height});
    }
    state.open = true;
}

std::vector<bool> ComputeStatusBarVisibility(float total_w, float left_reserved_w,
                                             std::span<const float> right_widths,
                                             std::size_t sticky_count) noexcept {
    std::vector<bool> visible(right_widths.size(), false);
    float remaining = std::max(0.0F, total_w - left_reserved_w);
    for (std::size_t i = 0; i < right_widths.size(); ++i) {
        const float w = std::max(0.0F, right_widths[i]);
        if (i < sticky_count || w <= remaining) {
            visible[i] = true;
            remaining = std::max(0.0F, remaining - w);
        } else {
            break;
        }
    }
    return visible;
}

ToolbarSearchLayout ComputeToolbarSearchLayout(float left_end_x, float right_edge_x, float top_y,
                                               float ctrl_h) noexcept {
    ToolbarSearchLayout out;
    constexpr float kFilterByBtnW = 92.0F;
    constexpr float kFilterByLabelW = 58.0F;
    constexpr float kMaxSearchW = 220.0F;
    constexpr float kMinSearchW = 120.0F;
    constexpr float kMinGap = 12.0F;

    const float avail = right_edge_x - (left_end_x + kMinGap);
    if (avail < kMinSearchW + kFilterByBtnW + 8.0F) {
        return out;
    }

    out.filter_btn = UiRect{right_edge_x - kFilterByBtnW, top_y, kFilterByBtnW, ctrl_h};
    const float with_label_needed = kMinSearchW + 8.0F + kFilterByLabelW + 4.0F + kFilterByBtnW;
    float search_right = out.filter_btn.x - 8.0F;
    if (avail >= with_label_needed) {
        out.filter_label =
            UiRect{out.filter_btn.x - kFilterByLabelW - 4.0F, top_y, kFilterByLabelW, ctrl_h};
        search_right = out.filter_label.x - 8.0F;
    }
    const float search_w =
        std::clamp(search_right - (left_end_x + kMinGap), kMinSearchW, kMaxSearchW);
    out.search = UiRect{search_right - search_w, top_y, search_w, ctrl_h};
    return out;
}

std::vector<float> ComputeInspectorTabWidths(float avail_w, std::span<const float> ideal_widths,
                                             float speed_w) noexcept {
    std::vector<float> widths(ideal_widths.begin(), ideal_widths.end());
    float total_left = 0.0F;
    for (float w : widths) {
        total_left += w;
    }
    const float budget = std::max(0.0F, avail_w - speed_w);
    if (total_left <= budget || total_left <= 0.0F || widths.empty()) {
        return widths;
    }
    const float scale = budget / total_left;
    for (float& w : widths) {
        w = std::max(28.0F, std::floor(w * scale));
    }
    return widths;
}

float ClampSplitBottomHeight(float bottom_h, float content_h, float min_table_h,
                             float min_bottom_h) noexcept {
    const float max_allowed = std::max(0.0F, content_h - min_table_h);
    if (max_allowed < min_bottom_h) {
        return std::clamp(bottom_h, 0.0F, max_allowed);
    }
    return std::clamp(bottom_h, min_bottom_h, max_allowed);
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

std::string ExtractIpFromEndpointString(std::string_view endpoint) {
    while (!endpoint.empty() && endpoint.front() == ' ') {
        endpoint.remove_prefix(1U);
    }
    while (!endpoint.empty() && endpoint.back() == ' ') {
        endpoint.remove_suffix(1U);
    }
    if (endpoint.empty()) {
        return {};
    }
    if (endpoint.front() == '[') {
        const std::size_t close = endpoint.find(']');
        if (close != std::string_view::npos) {
            return std::string(endpoint.substr(1U, close - 1U));
        }
    }
    const std::size_t first_colon = endpoint.find(':');
    const std::size_t last_colon = endpoint.rfind(':');
    if (first_colon != std::string_view::npos && first_colon == last_colon) {
        return std::string(endpoint.substr(0, last_colon));
    }
    return std::string(endpoint);
}

namespace {

[[nodiscard]] bool ContainsCI(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    const auto it = std::search(
        haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    return it != haystack.end();
}

} // namespace

bool MatchesTorrentSearchFilter(const TorrentSearchInput& t, std::string_view query,
                                SearchFilterBy mode) noexcept {
    if (query.empty()) {
        return true;
    }
    auto match_tag = [&]() noexcept {
        for (const auto& tag : t.tags) {
            if (ContainsCI(tag, query)) {
                return true;
            }
        }
        return false;
    };
    auto match_tracker = [&]() noexcept {
        for (const auto& url : t.tracker_urls) {
            if (ContainsCI(url, query)) {
                return true;
            }
        }
        return false;
    };
    auto match_hash = [&]() noexcept {
        return ContainsCI(t.info_hash_hex, query) || ContainsCI(t.info_hash_v2_hex, query);
    };

    switch (mode) {
    case SearchFilterBy::All:
        return ContainsCI(t.name, query) || ContainsCI(t.category, query) || match_tag() ||
               match_tracker() || ContainsCI(t.save_path, query) || match_hash();
    case SearchFilterBy::Name:
        return ContainsCI(t.name, query);
    case SearchFilterBy::Category:
        return ContainsCI(t.category, query);
    case SearchFilterBy::Tag:
        return match_tag();
    case SearchFilterBy::Tracker:
        return match_tracker();
    case SearchFilterBy::SavePath:
        return ContainsCI(t.save_path, query);
    case SearchFilterBy::Hash:
        return match_hash();
    }
    return false;
}

UiRect ComputeSearchClearRect(UiRect search_rect) noexcept {
    constexpr float kBtnSize = 18.0F;
    const float x = std::max(search_rect.x, search_rect.x + search_rect.w - kBtnSize - 4.0F);
    const float y = search_rect.y + std::max(0.0F, (search_rect.h - kBtnSize) * 0.5F);
    return UiRect{x, y, kBtnSize, kBtnSize};
}

std::string_view PostDownloadActionLabel(PostDownloadAction action) noexcept {
    switch (action) {
    case PostDownloadAction::None:
        return "Do Nothing";
    case PostDownloadAction::ExitHarbour:
        return "Exit Harbour";
    case PostDownloadAction::Sleep:
        return "Sleep System";
    case PostDownloadAction::Hibernate:
        return "Hibernate System";
    case PostDownloadAction::Shutdown:
        return "Shutdown System";
    }
    return "Do Nothing";
}

void PostDownloadStateMachine::SetAction(PostDownloadAction action) noexcept {
    action_ = action;
    deadline_.reset();
    if (action_ == PostDownloadAction::None) {
        saw_active_downloads_ = false;
    }
}

PostDownloadAction
PostDownloadStateMachine::OnTick(bool has_active_downloads,
                                 std::chrono::steady_clock::time_point now) noexcept {
    if (action_ == PostDownloadAction::None) {
        saw_active_downloads_ = has_active_downloads;
        deadline_.reset();
        return PostDownloadAction::None;
    }
    if (has_active_downloads) {
        saw_active_downloads_ = true;
        deadline_.reset();
        return PostDownloadAction::None;
    }
    if (!deadline_.has_value()) {
        if (saw_active_downloads_) {
            deadline_ = now + kCountdownDuration;
        }
        return PostDownloadAction::None;
    }
    if (now >= *deadline_) {
        const PostDownloadAction fire = action_;
        action_ = PostDownloadAction::None;
        saw_active_downloads_ = false;
        deadline_.reset();
        return fire;
    }
    return PostDownloadAction::None;
}

void PostDownloadStateMachine::Cancel() noexcept {
    action_ = PostDownloadAction::None;
    saw_active_downloads_ = false;
    deadline_.reset();
}

PostDownloadAction PostDownloadStateMachine::ExecuteNow() noexcept {
    const PostDownloadAction fire = action_;
    Cancel();
    return fire;
}

int PostDownloadStateMachine::RemainingSeconds(
    std::chrono::steady_clock::time_point now) const noexcept {
    if (!deadline_.has_value()) {
        return 0;
    }
    if (now >= *deadline_) {
        return 0;
    }
    const auto rem_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(*deadline_ - now).count();
    return static_cast<int>((rem_ms + 999) / 1000);
}

} // namespace harbour
