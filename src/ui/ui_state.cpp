#include "ui/ui_state.hpp"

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
    dict.emplace(
        "split_bottom_height",
        BencodeValue{static_cast<std::int64_t>(std::llround(state.split_bottom_height))}
    );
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
        s.split_bottom_height = static_cast<float>(
            std::clamp<std::int64_t>(*it->second.AsInt(), 120, 1200)
        );
    }
    bool migrated_from_9 = false;
    if (const auto it = dict->find("custom_col_widths");
        it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        if (list->size() == 9U) {
            migrated_from_9 = true;
            for (std::size_t i = 0; i < 9U; ++i) {
                if ((*list)[i].IsInt()) {
                    s.custom_col_widths[i + 1U] = static_cast<float>(
                        std::clamp<std::int64_t>(*(*list)[i].AsInt(), 0, 4000)
                    );
                }
            }
        } else {
            const std::size_t n = std::min<std::size_t>(list->size(), s.custom_col_widths.size());
            for (std::size_t i = 0; i < n; ++i) {
                if ((*list)[i].IsInt()) {
                    s.custom_col_widths[i] = static_cast<float>(
                        std::clamp<std::int64_t>(*(*list)[i].AsInt(), 0, 4000)
                    );
                }
            }
        }
    }
    if (const auto it = dict->find("visible_cols"); it != dict->end() && it->second.IsList()) {
        const auto* list = it->second.AsList();
        if (list->size() == 9U) {
            migrated_from_9 = true;
            for (std::size_t i = 0; i < 9U; ++i) {
                if ((*list)[i].IsInt()) {
                    s.visible_cols[i + 1U] = (*(*list)[i].AsInt() != 0);
                }
            }
        } else {
            const std::size_t n = std::min<std::size_t>(list->size(), s.visible_cols.size());
            for (std::size_t i = 0; i < n; ++i) {
                if ((*list)[i].IsInt()) {
                    s.visible_cols[i] = (*(*list)[i].AsInt() != 0);
                }
            }
        }
    }
    if (const auto it = dict->find("sort_column"); it != dict->end() && it->second.IsInt()) {
        const auto raw = static_cast<std::size_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 10));
        s.sort_column = (migrated_from_9 && raw < 9U) ? (raw + 1U) : raw;
    }
    if (const auto it = dict->find("sort_ascending"); it != dict->end() && it->second.IsInt()) {
        s.sort_ascending = (*it->second.AsInt() != 0);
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
