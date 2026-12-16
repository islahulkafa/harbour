#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "storage/disk_manager.hpp"

namespace harbour {

enum class TriState : std::uint8_t { Unchecked = 0, Indeterminate = 1, Checked = 2 };

enum class FolderPrioritySummary : std::uint8_t {
    Skip = 0,
    Low = 1,
    Normal = 2,
    High = 3,
    Mixed = 4
};

struct FileTreeEntryInput {
    std::string_view relative_path;
    std::uint64_t length{0};
    std::uint64_t completed_bytes{0};
    FilePriority priority{FilePriority::Normal};
};

struct FileTreeVisibleRow {
    std::uint32_t node_id{0};
    std::uint16_t depth{0};
    bool is_folder{false};
    bool expanded{true};
    bool is_last_sibling{true};
    std::uint32_t branch_mask{0};
    std::string name;
    std::string full_path;
    std::optional<std::size_t> file_index;
    std::uint64_t total_bytes{0};
    std::uint64_t completed_bytes{0};
    TriState check_state{TriState::Checked};
    FolderPrioritySummary priority_summary{FolderPrioritySummary::Normal};
};

class FileTreeModel {
public:
    void Rebuild(std::span<const FileTreeEntryInput> files, std::string_view filter = {});
    void ResetCollapsed() noexcept;
    void ToggleExpand(std::uint32_t node_id);
    void ExpandAll();
    void CollapseAll();

    [[nodiscard]] std::vector<std::size_t> DescendantFileIndices(std::uint32_t node_id) const;
    [[nodiscard]] const std::vector<FileTreeVisibleRow>& VisibleRows() const noexcept {
        return visible_rows_;
    }
    [[nodiscard]] const std::vector<std::size_t>& MatchedFileIndices() const noexcept {
        return matched_file_indices_;
    }

private:
    struct Node {
        std::uint32_t id{0};
        bool is_folder{false};
        std::string name;
        std::string full_path;
        std::optional<std::size_t> file_index;
        std::uint64_t total_bytes{0};
        std::uint64_t completed_bytes{0};
        TriState check_state{TriState::Checked};
        FolderPrioritySummary priority_summary{FolderPrioritySummary::Normal};
        std::vector<std::size_t> child_nodes;
    };

    void RefreshVisibleRows();
    void AggregateNode(std::size_t node_idx, std::span<const FileTreeEntryInput> files);
    void CollectVisible(std::size_t node_idx, std::uint16_t depth, std::uint32_t branch_mask,
                        bool is_last);
    void CollectDescendants(std::size_t node_idx, std::vector<std::size_t>& out) const;

    std::vector<Node> nodes_;
    std::vector<std::size_t> root_children_;
    std::unordered_set<std::string> collapsed_paths_;
    std::vector<FileTreeVisibleRow> visible_rows_;
    std::vector<std::size_t> matched_file_indices_;
    bool force_expand_{false};
};

} // namespace harbour
