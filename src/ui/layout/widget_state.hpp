#pragma once

#include "ui/layout/yoga_node.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace harbour {

struct TextInputState {
    std::string text;
    std::string placeholder;
    std::size_t cursor{0};
    std::size_t anchor{0};
    bool focused{false};

    void SetText(std::string value);
    void Focus(bool select_all = false) noexcept;
    void Blur() noexcept;

    [[nodiscard]] bool HasSelection() const noexcept { return cursor != anchor; }
    [[nodiscard]] std::pair<std::size_t, std::size_t> SelectionRange() const noexcept;
    [[nodiscard]] std::string_view SelectedText() const noexcept;

    void SelectAll() noexcept;
    void DeleteSelection();
    void InsertText(std::string_view utf8);
    void InsertChar(std::uint32_t codepoint);
    void Backspace();
    void DeleteForward();
    void MoveLeft(bool extend_selection) noexcept;
    void MoveRight(bool extend_selection) noexcept;
    void MoveHome(bool extend_selection) noexcept;
    void MoveEnd(bool extend_selection) noexcept;
};

struct ScrollState {
    float offset_y{0.0F};
    float target_offset_y{0.0F};
    float content_height{0.0F};
    float viewport_height{0.0F};

    void SetBounds(float content_h, float viewport_h) noexcept;
    void ScrollBy(float delta_y) noexcept;
    void SmoothScrollBy(float delta_y, bool animate) noexcept;
    void ScrollToSmooth(float y, bool animate) noexcept;
    bool StepAnimation(float dt_sec, bool animate) noexcept;
    void Clamp() noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] float MaxScroll() const noexcept;
    [[nodiscard]] UiRect ScrollbarThumbRect(UiRect track) const noexcept;
};

struct SplitPaneState {
    float bottom_height{220.0F};
    float min_bottom_height{110.0F};
    float max_bottom_height{480.0F};
    bool dragging{false};
    float drag_start_y{0.0F};
    float drag_start_height{220.0F};

    void BeginDrag(float pointer_y) noexcept;
    void UpdateDrag(float pointer_y, float total_available_height) noexcept;
    void EndDrag() noexcept;
};

struct TooltipZone {
    UiRect rect{};
    std::string text;
};

struct DropdownState {
    bool open{false};
    int id{0};
    std::size_t selected_index{0};
    std::vector<std::string> options;
    UiRect trigger_rect{};
    UiRect popup_rect{};
    std::vector<UiRect> item_rects;

    void Close() noexcept;
    [[nodiscard]] std::optional<std::size_t> HitTestItem(float x, float y) const noexcept;
};

void LayoutDropdownPopup(DropdownState& state, UiRect trigger, float window_w, float window_h,
                         float item_h = 24.0F, float min_w = 0.0F) noexcept;

struct DialogMetrics {
    static constexpr float kMargin = 12.0F;
    static constexpr float kFooterH = 44.0F;
    static constexpr float kInputH = 26.0F;
    static constexpr float kButtonH = 28.0F;
    static constexpr float kGroupPad = 12.0F;
    static constexpr float kGroupTopOffset = 22.0F;
    static constexpr float kRowGap = 8.0F;
    static constexpr float kSectionGap = 10.0F;
};

[[nodiscard]] UiRect ComputeDialogBodyRect(float win_w, float win_h) noexcept;
[[nodiscard]] std::pair<UiRect, UiRect> ComputeDialogFooterButtons(float win_w, float win_h,
                                                                   float primary_w = 92.0F,
                                                                   float cancel_w = 88.0F) noexcept;
bool CycleTextInputFocus(std::span<TextInputState* const> inputs, bool reverse) noexcept;

[[nodiscard]] std::string FormatBytes(std::uint64_t bytes);
[[nodiscard]] std::string FormatSpeed(std::uint64_t bytes_per_sec);
[[nodiscard]] std::string FormatEta(std::uint64_t seconds);
[[nodiscard]] std::string FormatDiskCacheMetric(std::uint64_t hits, std::uint64_t misses,
                                                std::size_t cache_bytes);
[[nodiscard]] std::string FormatSelectionSummary(std::size_t count, std::uint64_t total_bytes);
[[nodiscard]] std::string JoinSelectedStrings(std::span<const std::string_view> items);

struct BatchTorrentOptionValues {
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    double seed_ratio_override{-1.0};
    std::int32_t seed_time_override_minutes{-1};
};

struct BatchTorrentOptionsInit {
    std::optional<std::uint64_t> download_limit_bps;
    std::optional<std::uint64_t> upload_limit_bps;
    std::optional<double> seed_ratio_override;
    std::optional<std::int32_t> seed_time_override_minutes;
};

[[nodiscard]] BatchTorrentOptionsInit
ComputeBatchTorrentOptionsInit(std::span<const BatchTorrentOptionValues> items);

} // namespace harbour
