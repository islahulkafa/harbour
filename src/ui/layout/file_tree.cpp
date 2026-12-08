#include "ui/layout/file_tree.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace harbour {

namespace {

[[nodiscard]] std::vector<std::string_view> SplitPathSegments(std::string_view path) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start < path.size()) {
        while (start < path.size() && (path[start] == '/' || path[start] == '\\')) {
            ++start;
        }
        if (start >= path.size()) {
            break;
        }
        std::size_t end = start;
        while (end < path.size() && path[end] != '/' && path[end] != '\\') {
            ++end;
        }
        parts.push_back(path.substr(start, end - start));
        start = end;
    }
    return parts;
}

[[nodiscard]] bool CaseInsensitiveLess(std::string_view a, std::string_view b) noexcept {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char ca =
            static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb =
            static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb;
        }
    }
    return a.size() < b.size();
}

[[nodiscard]] FolderPrioritySummary FromFilePriority(FilePriority prio) noexcept {
    switch (prio) {
    case FilePriority::Skip:
        return FolderPrioritySummary::Skip;
    case FilePriority::Low:
        return FolderPrioritySummary::Low;
    case FilePriority::Normal:
        return FolderPrioritySummary::Normal;
    case FilePriority::High:
        return FolderPrioritySummary::High;
    }
    return FolderPrioritySummary::Normal;
}

} // namespace

void FileTreeModel::ResetCollapsed() noexcept { collapsed_paths_.clear(); }

void FileTreeModel::Rebuild(std::span<const FileTreeEntryInput> files) {
    nodes_.clear();
    root_children_.clear();
    visible_rows_.clear();

    if (files.empty()) {
        return;
    }

    std::unordered_map<std::string, std::size_t> folder_map;
    std::uint32_t next_id = 1;

    auto ensure_folder = [&](std::string_view full_path, std::string_view name,
                             std::optional<std::size_t> parent_idx) -> std::size_t {
        const std::string key(full_path);
        if (const auto it = folder_map.find(key); it != folder_map.end()) {
            return it->second;
        }
        const std::size_t idx = nodes_.size();
        Node node;
        node.id = next_id++;
        node.is_folder = true;
        node.name = std::string(name);
        node.full_path = key;
        nodes_.push_back(std::move(node));
        folder_map.emplace(key, idx);
        if (parent_idx.has_value()) {
            nodes_[*parent_idx].child_nodes.push_back(idx);
        } else {
            root_children_.push_back(idx);
        }
        return idx;
    };

    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto parts = SplitPathSegments(files[i].relative_path);
        if (parts.empty()) {
            continue;
        }
        std::optional<std::size_t> parent_idx;
        std::string accum_path;
        for (std::size_t s = 0; s + 1U < parts.size(); ++s) {
            if (!accum_path.empty()) {
                accum_path.push_back('/');
            }
            accum_path.append(parts[s]);
            parent_idx = ensure_folder(accum_path, parts[s], parent_idx);
        }
        if (!accum_path.empty()) {
            accum_path.push_back('/');
        }
        accum_path.append(parts.back());

        const std::size_t leaf_idx = nodes_.size();
        Node leaf;
        leaf.id = next_id++;
        leaf.is_folder = false;
        leaf.name = std::string(parts.back());
        leaf.full_path = std::move(accum_path);
        leaf.file_index = i;
        leaf.total_bytes = files[i].length;
        leaf.completed_bytes = std::min(files[i].completed_bytes, files[i].length);
        leaf.check_state =
            (files[i].priority == FilePriority::Skip) ? TriState::Unchecked : TriState::Checked;
        leaf.priority_summary = FromFilePriority(files[i].priority);
        nodes_.push_back(std::move(leaf));

        if (parent_idx.has_value()) {
            nodes_[*parent_idx].child_nodes.push_back(leaf_idx);
        } else {
            root_children_.push_back(leaf_idx);
        }
    }

    auto sort_children = [&](std::vector<std::size_t>& children) {
        std::sort(children.begin(), children.end(), [&](std::size_t a, std::size_t b) {
            const Node& na = nodes_[a];
            const Node& nb = nodes_[b];
            if (na.is_folder != nb.is_folder) {
                return na.is_folder;
            }
            return CaseInsensitiveLess(na.name, nb.name);
        });
    };

    sort_children(root_children_);
    for (auto& node : nodes_) {
        if (node.is_folder && !node.child_nodes.empty()) {
            sort_children(node.child_nodes);
        }
    }

    for (const std::size_t root_idx : root_children_) {
        AggregateNode(root_idx, files);
    }

    RefreshVisibleRows();
}

void FileTreeModel::AggregateNode(std::size_t node_idx, std::span<const FileTreeEntryInput> files) {
    Node& node = nodes_[node_idx];
    if (!node.is_folder) {
        return;
    }
    std::uint64_t total = 0;
    std::uint64_t completed = 0;
    bool any_checked = false;
    bool any_unchecked = false;
    bool has_prio = false;
    FolderPrioritySummary first_prio = FolderPrioritySummary::Normal;
    bool prio_mixed = false;

    for (const std::size_t child_idx : node.child_nodes) {
        AggregateNode(child_idx, files);
        const Node& child = nodes_[child_idx];
        total += child.total_bytes;
        completed += child.completed_bytes;

        if (child.check_state == TriState::Checked) {
            any_checked = true;
        } else if (child.check_state == TriState::Unchecked) {
            any_unchecked = true;
        } else {
            any_checked = true;
            any_unchecked = true;
        }

        if (!has_prio) {
            has_prio = true;
            first_prio = child.priority_summary;
        } else if (child.priority_summary != first_prio ||
                   child.priority_summary == FolderPrioritySummary::Mixed) {
            prio_mixed = true;
        }
    }

    node.total_bytes = total;
    node.completed_bytes = completed;
    if (any_checked && any_unchecked) {
        node.check_state = TriState::Indeterminate;
    } else if (any_checked) {
        node.check_state = TriState::Checked;
    } else {
        node.check_state = TriState::Unchecked;
    }
    node.priority_summary = prio_mixed ? FolderPrioritySummary::Mixed : first_prio;
}

void FileTreeModel::RefreshVisibleRows() {
    visible_rows_.clear();
    for (std::size_t i = 0; i < root_children_.size(); ++i) {
        const bool is_last = (i + 1U == root_children_.size());
        CollectVisible(root_children_[i], 0U, 0U, is_last);
    }
}

void FileTreeModel::CollectVisible(std::size_t node_idx, std::uint16_t depth,
                                   std::uint32_t branch_mask, bool is_last) {
    const Node& node = nodes_[node_idx];
    const bool expanded = !node.is_folder || !collapsed_paths_.contains(node.full_path);

    visible_rows_.push_back(FileTreeVisibleRow{
        .node_id = node.id,
        .depth = depth,
        .is_folder = node.is_folder,
        .expanded = expanded,
        .is_last_sibling = is_last,
        .branch_mask = branch_mask,
        .name = node.name,
        .full_path = node.full_path,
        .file_index = node.file_index,
        .total_bytes = node.total_bytes,
        .completed_bytes = node.completed_bytes,
        .check_state = node.check_state,
        .priority_summary = node.priority_summary,
    });

    if (node.is_folder && expanded) {
        std::uint32_t child_mask = branch_mask;
        if (!is_last && depth < 32U) {
            child_mask |= (1U << depth);
        }
        for (std::size_t i = 0; i < node.child_nodes.size(); ++i) {
            const bool child_last = (i + 1U == node.child_nodes.size());
            CollectVisible(node.child_nodes[i], static_cast<std::uint16_t>(depth + 1U), child_mask,
                           child_last);
        }
    }
}

void FileTreeModel::ToggleExpand(std::uint32_t node_id) {
    for (const auto& node : nodes_) {
        if (node.id == node_id && node.is_folder) {
            if (!collapsed_paths_.erase(node.full_path)) {
                collapsed_paths_.insert(node.full_path);
            }
            RefreshVisibleRows();
            return;
        }
    }
}

void FileTreeModel::ExpandAll() {
    collapsed_paths_.clear();
    RefreshVisibleRows();
}

void FileTreeModel::CollapseAll() {
    for (const auto& node : nodes_) {
        if (node.is_folder) {
            collapsed_paths_.insert(node.full_path);
        }
    }
    RefreshVisibleRows();
}

std::vector<std::size_t> FileTreeModel::DescendantFileIndices(std::uint32_t node_id) const {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (nodes_[i].id == node_id) {
            CollectDescendants(i, out);
            break;
        }
    }
    return out;
}

void FileTreeModel::CollectDescendants(std::size_t node_idx, std::vector<std::size_t>& out) const {
    const Node& node = nodes_[node_idx];
    if (!node.is_folder) {
        if (node.file_index.has_value()) {
            out.push_back(*node.file_index);
        }
        return;
    }
    for (const std::size_t child_idx : node.child_nodes) {
        CollectDescendants(child_idx, out);
    }
}

} // namespace harbour
