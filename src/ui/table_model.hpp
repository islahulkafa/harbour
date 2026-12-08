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

[[nodiscard]] inline VisibleRows ComputeVisibleRows(
    std::size_t total_rows,
    float row_height,
    float scroll_y,
    float viewport_height
) noexcept {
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

[[nodiscard]] inline std::optional<std::size_t> HitTestColumnHeader(
    float local_x,
    std::span<const float> col_widths
) noexcept {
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

inline constexpr std::array<float, 9> kMinTableColumnWidths{
    120.0F, 64.0F, 96.0F, 72.0F, 68.0F, 68.0F, 56.0F, 56.0F, 48.0F
};

[[nodiscard]] inline std::optional<std::size_t> HitTestColumnDivider(
    float local_x,
    std::span<const float> col_widths,
    float tolerance = 4.0F
) noexcept {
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

[[nodiscard]] inline std::array<float, 9> ComputeTableColumnWidths(
    float available_width,
    std::span<const float, 9> custom_widths,
    std::span<const bool, 9> visible_cols
) noexcept {
    // Columns: Name, Size, Progress, Status, Down, Up, ETA, Peers, Ratio
    std::array<float, 9> cols{220.0F, 84.0F, 132.0F, 96.0F, 88.0F, 88.0F, 72.0F, 72.0F, 56.0F};
    if (available_width <= 0.0F) {
        cols.fill(0.0F);
        return cols;
    }

    std::array<bool, 9> vis{};
    for (std::size_t i = 0; i < 9; ++i) {
        vis[i] = visible_cols[i];
    }
    vis[0] = true;

    bool has_custom = false;
    for (std::size_t i = 0; i < 9; ++i) {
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
    for (std::size_t i = 1; i < cols.size(); ++i) {
        secondary_sum += cols[i];
    }

    constexpr float kMinNameWidth = 148.0F;
    constexpr float kMaxNameWidth = 240.0F;
    if (available_width >= kMinNameWidth + secondary_sum) {
        const float extra = available_width - secondary_sum;
        cols[0] = std::min(kMaxNameWidth, extra);
        if (extra > kMaxNameWidth && secondary_sum > 0.0F) {
            const float scale = (available_width - cols[0]) / secondary_sum;
            for (std::size_t i = 1; i < cols.size(); ++i) {
                cols[i] *= scale;
            }
        }
        return cols;
    }

    // Drop Ratio, then Peers, then ETA when viewport is narrow before shrinking remaining columns
    for (std::size_t drop_idx : {std::size_t{8}, std::size_t{7}, std::size_t{6}}) {
        if (available_width < kMinNameWidth + secondary_sum && cols[drop_idx] > 0.0F) {
            secondary_sum -= cols[drop_idx];
            cols[drop_idx] = 0.0F;
        }
    }

    if (available_width >= kMinNameWidth + secondary_sum) {
        cols[0] = available_width - secondary_sum;
        return cols;
    }

    const float target_name = std::min(kMinNameWidth, available_width * 0.36F);
    const float rem = std::max(0.0F, available_width - target_name);
    const float scale = secondary_sum > 0.0F ? (rem / secondary_sum) : 0.0F;
    cols[0] = target_name;
    for (std::size_t i = 1; i < cols.size(); ++i) {
        cols[i] *= scale;
    }
    return cols;
}

[[nodiscard]] inline std::array<float, 9> ComputeTableColumnWidths(float available_width) noexcept {
    static constexpr std::array<float, 9> kNoCustom{};
    static constexpr std::array<bool, 9> kAllVisible{
        true, true, true, true, true, true, true, true, true
    };
    return ComputeTableColumnWidths(available_width, kNoCustom, kAllVisible);
}

inline void ResizeTableColumn(
    std::array<float, 9>& custom_widths,
    std::span<const float, 9> current_widths,
    std::size_t col,
    float new_width,
    float available_width
) noexcept {
    if (col >= 9U || current_widths[col] <= 0.0F) {
        return;
    }
    for (std::size_t i = 0; i < 9U; ++i) {
        if (custom_widths[i] <= 0.0F && current_widths[i] > 0.0F) {
            custom_widths[i] = current_widths[i];
        }
    }
    std::optional<std::size_t> next_col;
    for (std::size_t i = col + 1U; i < 9U; ++i) {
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
