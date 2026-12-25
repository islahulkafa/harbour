#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "ui/layout/table_model.hpp"

namespace harbour {

struct UiState {
    bool has_window_rect{false};
    int window_x{0};
    int window_y{0};
    int window_w{1280};
    int window_h{760};
    bool window_maximized{false};
    float split_bottom_height{240.0F};
    bool inspector_open{true};
    bool sidebar_visible{true};
    std::size_t sort_column{1};
    bool sort_ascending{true};
    std::array<float, kTableColumnCount> custom_col_widths{};
    std::array<bool, kTableColumnCount> visible_cols{kDefaultVisibleColumns};
    std::array<std::size_t, kTableColumnCount> column_order{kDefaultColumnOrder};
    std::vector<std::string> search_history;
    std::string last_save_dir;
};

[[nodiscard]] std::vector<std::byte> EncodeUiState(const UiState& state);
[[nodiscard]] Result<UiState> DecodeUiState(std::span<const std::byte> data);
[[nodiscard]] Result<UiState> LoadUiState(const std::filesystem::path& path);
[[nodiscard]] Result<void> SaveUiStateAtomic(const std::filesystem::path& path,
                                             const UiState& state);

} // namespace harbour
