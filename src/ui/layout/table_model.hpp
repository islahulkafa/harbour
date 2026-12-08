#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>

namespace harbour {

struct VisibleRows {
    std::size_t first{0};
    std::size_t last_exclusive{0};
    float first_row_y{0.0F};
};

[[nodiscard]] inline VisibleRows ComputeVisibleRows(std::size_t total_rows, float row_height,
                                                    float scroll_y,
                                                    float viewport_height) noexcept {
    if (total_rows == 0U || row_height <= 0.0F || viewport_height <= 0.0F) {
        return {};
    }
    const float clamped_scroll = std::max(0.0F, scroll_y);
    const auto first = static_cast<std::size_t>(std::floor(clamped_scroll / row_height));
    if (first >= total_rows) {
        return {};
    }
    const float first_y = static_cast<float>(first) * row_height - clamped_scroll;
    const auto visible_count =
        static_cast<std::size_t>(std::ceil((viewport_height - first_y) / row_height));
    const std::size_t last = std::min(total_rows, first + visible_count);
    return VisibleRows{first, last, first_y};
}

[[nodiscard]] inline std::optional<std::size_t>
HitTestColumnHeader(float local_x, std::span<const float> col_widths) noexcept {
    if (local_x < 0.0F) {
        return std::nullopt;
    }
    float x = 0.0F;
    for (std::size_t i = 0; i < col_widths.size(); ++i) {
        if (local_x >= x && local_x < x + col_widths[i]) {
            return i;
        }
        x += col_widths[i];
    }
    return std::nullopt;
}

inline constexpr std::size_t kTableColumnCount = 12U;
inline constexpr std::size_t kTableNameColumn = 1U;

inline constexpr std::array<float, kTableColumnCount> kMinTableColumnWidths{
    34.0F, 120.0F, 64.0F, 92.0F, 72.0F, 54.0F, 54.0F, 68.0F, 68.0F, 54.0F, 46.0F, 72.0F};

[[nodiscard]] inline std::optional<std::size_t>
HitTestColumnDivider(float local_x, std::span<const float> col_widths,
                     float tolerance = 4.0F) noexcept {
    std::optional<std::size_t> last_visible;
    for (std::size_t i = 0; i < col_widths.size(); ++i) {
        if (col_widths[i] > 0.0F) {
            last_visible = i;
        }
    }
    if (!last_visible.has_value()) {
        return std::nullopt;
    }
    float x = 0.0F;
    for (std::size_t i = 0; i < col_widths.size(); ++i) {
        if (col_widths[i] <= 0.0F) {
            continue;
        }
        x += col_widths[i];
        if (i != *last_visible && std::abs(local_x - x) <= tolerance) {
            return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline std::array<float, kTableColumnCount>
ComputeTableColumnWidths(float available_width,
                         std::span<const float, kTableColumnCount> custom_widths,
                         std::span<const bool, kTableColumnCount> visible_cols) noexcept {
    // Columns: #, Name, Size, Progress, Status, Seeds, Peers, Down Speed, Up Speed, ETA, Ratio,
    // Category
    std::array<float, kTableColumnCount> cols{36.0F, 240.0F, 76.0F, 124.0F, 96.0F, 72.0F,
                                              72.0F, 84.0F,  84.0F, 64.0F,  52.0F, 84.0F};
    if (available_width <= 0.0F) {
        cols.fill(0.0F);
        return cols;
    }

    std::array<bool, kTableColumnCount> vis{};
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        vis[i] = visible_cols[i];
    }
    vis[kTableNameColumn] = true;

    bool has_custom = false;
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        if (!vis[i]) {
            cols[i] = 0.0F;
        } else if (custom_widths[i] > 0.0F) {
            has_custom = true;
            cols[i] = std::max(kMinTableColumnWidths[i], custom_widths[i]);
        }
    }

    if (has_custom) {
        float sum = 0.0F;
        for (float w : cols) {
            sum += w;
        }
        if (sum > available_width && sum > 0.0F) {
            const float scale = available_width / sum;
            for (float& w : cols) {
                w *= scale;
            }
        }
        return cols;
    }

    float secondary_sum = 0.0F;
    for (std::size_t i = 0; i < cols.size(); ++i) {
        if (i != kTableNameColumn) {
            secondary_sum += cols[i];
        }
    }

    constexpr float kMinNameWidth = 148.0F;
    constexpr float kMaxNameWidth = 240.0F;
    if (available_width >= kMinNameWidth + secondary_sum) {
        const float extra = available_width - secondary_sum;
        cols[kTableNameColumn] = std::min(kMaxNameWidth, extra);
        if (extra > kMaxNameWidth && secondary_sum > 0.0F) {
            const float scale = (available_width - cols[kTableNameColumn]) / secondary_sum;
            for (std::size_t i = 0; i < cols.size(); ++i) {
                if (i != kTableNameColumn) {
                    cols[i] *= scale;
                }
            }
        }
        return cols;
    }

    for (std::size_t drop_idx :
         {std::size_t{11}, std::size_t{10}, std::size_t{9}, std::size_t{6}, std::size_t{0}}) {
        if (available_width < kMinNameWidth + secondary_sum && cols[drop_idx] > 0.0F) {
            secondary_sum -= cols[drop_idx];
            cols[drop_idx] = 0.0F;
        }
    }

    if (available_width >= kMinNameWidth + secondary_sum) {
        cols[kTableNameColumn] = available_width - secondary_sum;
        return cols;
    }

    const float target_name = std::min(kMinNameWidth, available_width * 0.36F);
    const float rem = std::max(0.0F, available_width - target_name);
    const float scale = secondary_sum > 0.0F ? (rem / secondary_sum) : 0.0F;
    cols[kTableNameColumn] = target_name;
    for (std::size_t i = 0; i < cols.size(); ++i) {
        if (i != kTableNameColumn) {
            cols[i] *= scale;
        }
    }
    return cols;
}

[[nodiscard]] inline std::array<float, kTableColumnCount>
ComputeTableColumnWidths(float available_width) noexcept {
    static constexpr std::array<float, kTableColumnCount> kNoCustom{};
    static constexpr std::array<bool, kTableColumnCount> kAllVisible{
        true, true, true, true, true, true, true, true, true, true, true, true};
    return ComputeTableColumnWidths(available_width, kNoCustom, kAllVisible);
}

inline void ResizeTableColumn(std::array<float, kTableColumnCount>& custom_widths,
                              std::span<const float, kTableColumnCount> current_widths,
                              std::size_t col, float new_width, float available_width) noexcept {
    if (col >= kTableColumnCount || current_widths[col] <= 0.0F) {
        return;
    }
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        if (custom_widths[i] <= 0.0F && current_widths[i] > 0.0F) {
            custom_widths[i] = current_widths[i];
        }
    }
    std::optional<std::size_t> next_col;
    for (std::size_t i = col + 1U; i < kTableColumnCount; ++i) {
        if (current_widths[i] > 0.0F) {
            next_col = i;
            break;
        }
    }
    const float min_w = kMinTableColumnWidths[col];
    if (next_col.has_value()) {
        const float pair_total = current_widths[col] + current_widths[*next_col];
        const float max_w = std::max(min_w, pair_total - kMinTableColumnWidths[*next_col]);
        const float clamped = std::clamp(new_width, min_w, max_w);
        custom_widths[col] = clamped;
        custom_widths[*next_col] = pair_total - clamped;
        return;
    }
    const float max_w = std::max(min_w, available_width - 120.0F);
    custom_widths[col] = std::clamp(new_width, min_w, max_w);
}

} // namespace harbour
