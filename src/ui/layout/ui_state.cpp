#include "ui/layout/ui_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <system_error>

#include "bencode/bencode.hpp"
#include "platform/file.hpp"

namespace harbour {

std::vector<std::byte> EncodeUiState(const UiState& state) {
    BencodeDict dict;
    dict.emplace("has_window_rect", BencodeValue{std::int64_t{state.has_window_rect ? 1 : 0}});
    dict.emplace("window_x", BencodeValue{static_cast<std::int64_t>(state.window_x)});
    dict.emplace("window_y", BencodeValue{static_cast<std::int64_t>(state.window_y)});
    dict.emplace("window_w", BencodeValue{static_cast<std::int64_t>(state.window_w)});
    dict.emplace("window_h", BencodeValue{static_cast<std::int64_t>(state.window_h)});
    dict.emplace("window_maximized", BencodeValue{std::int64_t{state.window_maximized ? 1 : 0}});
    dict.emplace("split_bottom_height",
                 BencodeValue{static_cast<std::int64_t>(std::llround(state.split_bottom_height))});
    dict.emplace("inspector_open", BencodeValue{std::int64_t{state.inspector_open ? 1 : 0}});
    dict.emplace("sidebar_visible", BencodeValue{std::int64_t{state.sidebar_visible ? 1 : 0}});
    dict.emplace("sort_column", BencodeValue{static_cast<std::int64_t>(state.sort_column)});
    dict.emplace("sort_ascending", BencodeValue{std::int64_t{state.sort_ascending ? 1 : 0}});

    BencodeList widths;
    widths.reserve(state.custom_col_widths.size());
    for (float w : state.custom_col_widths) {
        widths.emplace_back(static_cast<std::int64_t>(std::llround(std::max(0.0F, w))));
    }
    dict.emplace("custom_col_widths", BencodeValue{std::move(widths)});

    BencodeList visible;
    visible.reserve(state.visible_cols.size());
    for (bool v : state.visible_cols) {
        visible.emplace_back(std::int64_t{v ? 1 : 0});
    }
    dict.emplace("visible_cols", BencodeValue{std::move(visible)});

    BencodeList order;
    order.reserve(state.column_order.size());
    for (std::size_t col : state.column_order) {
        order.emplace_back(static_cast<std::int64_t>(col));
    }
    dict.emplace("column_order", BencodeValue{std::move(order)});

    if (!state.last_save_dir.empty()) {
        dict.emplace("last_save_dir", BencodeValue{state.last_save_dir});
    }
    if (!state.search_history.empty()) {
        BencodeList hist;
        const std::size_t cap = std::min<std::size_t>(state.search_history.size(), 15U);
        hist.reserve(cap);
        for (std::size_t i = 0U; i < cap; ++i) {
            if (!state.search_history[i].empty()) {
                hist.emplace_back(state.search_history[i]);
            }
        }
        if (!hist.empty()) {
            dict.emplace("search_history", BencodeValue{std::move(hist)});
        }
    }

    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<UiState> DecodeUiState(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "UI state file is not a Bencode dictionary");
    }

    UiState s;
    if (const auto it = dict->find("has_window_rect"); it != dict->end() && it->second.IsInt()) {
        s.has_window_rect = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("window_x"); it != dict->end() && it->second.IsInt()) {
        s.window_x = static_cast<int>(std::clamp<std::int64_t>(*it->second.AsInt(), -32000, 32000));
    }
    if (const auto it = dict->find("window_y"); it != dict->end() && it->second.IsInt()) {
        s.window_y = static_cast<int>(std::clamp<std::int64_t>(*it->second.AsInt(), -32000, 32000));
    }
    if (const auto it = dict->find("window_w"); it != dict->end() && it->second.IsInt()) {
        s.window_w = static_cast<int>(std::clamp<std::int64_t>(*it->second.AsInt(), 640, 16000));
    }
    if (const auto it = dict->find("window_h"); it != dict->end() && it->second.IsInt()) {
        s.window_h = static_cast<int>(std::clamp<std::int64_t>(*it->second.AsInt(), 420, 16000));
    }
    if (const auto it = dict->find("window_maximized"); it != dict->end() && it->second.IsInt()) {
        s.window_maximized = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("split_bottom_height");
        it != dict->end() && it->second.IsInt()) {
        s.split_bottom_height =
            static_cast<float>(std::clamp<std::int64_t>(*it->second.AsInt(), 120, 1200));
    }
    if (const auto it = dict->find("inspector_open"); it != dict->end() && it->second.IsInt()) {
        s.inspector_open = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("sidebar_visible"); it != dict->end() && it->second.IsInt()) {
        s.sidebar_visible = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("custom_col_widths"); it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        const auto count = std::min(list->size(), s.custom_col_widths.size());
        for (std::size_t i = 0; i < count; ++i) {
            if ((*list)[i].IsInt()) {
                s.custom_col_widths[i] =
                    static_cast<float>(std::clamp<std::int64_t>(*(*list)[i].AsInt(), 0, 4000));
            }
        }
    }
    if (const auto it = dict->find("visible_cols"); it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        const auto count = std::min(list->size(), s.visible_cols.size());
        for (std::size_t i = 0; i < count; ++i) {
            if ((*list)[i].IsInt()) {
                s.visible_cols[i] = (*(*list)[i].AsInt() != 0);
            }
        }
    }
    if (const auto it = dict->find("column_order"); it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        std::vector<std::size_t> raw;
        raw.reserve(std::min(list->size(), kTableColumnCount));
        for (const auto& elem : *list) {
            if (elem.IsInt() && *elem.AsInt() >= 0 &&
                *elem.AsInt() < static_cast<std::int64_t>(kTableColumnCount)) {
                raw.push_back(static_cast<std::size_t>(*elem.AsInt()));
            }
        }
        s.column_order = NormalizeColumnOrder(raw);
    }
    if (const auto it = dict->find("sort_column"); it != dict->end() && it->second.IsInt()) {
        s.sort_column = static_cast<std::size_t>(
            std::clamp<std::int64_t>(*it->second.AsInt(), 0, kTableColumnCount - 1U));
    }
    if (const auto it = dict->find("sort_ascending"); it != dict->end() && it->second.IsInt()) {
        s.sort_ascending = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("last_save_dir"); it != dict->end() && it->second.IsBytes()) {
        s.last_save_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("search_history"); it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        const std::size_t cap = std::min<std::size_t>(list->size(), 15U);
        s.search_history.reserve(cap);
        for (std::size_t i = 0U; i < cap; ++i) {
            if ((*list)[i].IsBytes() && !(*list)[i].AsBytes()->empty()) {
                s.search_history.push_back(*(*list)[i].AsBytes());
            }
        }
    }
    s.visible_cols[1] = true;
    return s;
}

Result<UiState> LoadUiState(const std::filesystem::path& path) {
    auto f = NativeFile::OpenReadOnly(path);
    if (!f) {
        return std::unexpected(f.error());
    }
    auto sz = f->Size();
    if (!sz) {
        return std::unexpected(sz.error());
    }
    if (*sz > 1024ULL * 1024ULL) {
        return MakeError(ErrorCode::ParseError, "UI state file exceeds maximum size");
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(*sz));
    if (*sz > 0ULL) {
        auto rd = f->ReadAt(0, bytes);
        if (!rd) {
            return std::unexpected(rd.error());
        }
        bytes.resize(*rd);
    }
    return DecodeUiState(bytes);
}

Result<void> SaveUiStateAtomic(const std::filesystem::path& path, const UiState& state) {
    const std::vector<std::byte> bytes = EncodeUiState(state);
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        auto f = NativeFile::OpenReadWrite(tmp, true);
        if (!f) {
            return std::unexpected(f.error());
        }
        if (auto sl = f->SetLength(0); !sl) {
            return std::unexpected(sl.error());
        }
        if (!bytes.empty()) {
            if (auto wr = f->WriteAt(0, bytes); !wr) {
                return std::unexpected(wr.error());
            }
        }
        if (auto fl = f->Flush(); !fl) {
            return std::unexpected(fl.error());
        }
        f->Close();
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            return MakeError(ErrorCode::IoError, ec.message());
        }
    }
    return {};
}

} // namespace harbour
