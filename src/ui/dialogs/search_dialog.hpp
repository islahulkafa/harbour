#pragma once

#include "session/search_engine.hpp"
#include "session/snapshot.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include <array>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace harbour {

struct SearchDialogAction {
    enum class Type { Add, Remove, Test, Search, Clear, Download, ClearHistory };
    explicit SearchDialogAction(Type kind) : type(kind) {}
    Type type;
    TorznabIndexerConfig indexer{};
    std::string id;
    std::vector<std::string> ids;
    std::string query;
    std::string category;
    bool paused{false};
};

class SearchDialog {
public:
    void Open(const SessionSnapshot* snapshot, std::vector<std::string> history = {});
    void Close();
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }
    [[nodiscard]] std::optional<SearchDialogAction> TakeAction() {
        return std::exchange(action_, std::nullopt);
    }
    void Draw(SkCanvas* canvas, float width, float height, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible, const SessionSnapshot* snapshot);
    bool OnMouseMove(float x, float y);
    void OnMouseDown(float x, float y, const SessionSnapshot* snapshot, HWND owner,
                     bool ctrl = false, bool shift = false);
    void OnDoubleClick(float x, float y);
    void OnMouseUp();
    void OnMouseWheel(float delta);
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift, const TextInputKeyCallbacks& clip);
    bool OnChar(std::uint32_t codepoint);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;

private:
    enum Field : std::size_t { Query, Filter, Label, Name, Url, Key, FieldCount };
    void Download();
    void ResetIndexer();
    void Submit();
    void SelectTab(bool indexers);
    void DrawTable(SkCanvas* canvas, const DialogFonts& fonts, const ThemePalette& palette,
                   const SearchSnapshot& search);
    void DrawCategories(SkCanvas* canvas, const DialogFonts& fonts, const ThemePalette& palette,
                        const SearchSnapshot& search, float width, float height);
    [[nodiscard]] UiRect Track() const noexcept;
    [[nodiscard]] bool CanSubmit() const;

    bool open_{false};
    bool indexers_{false};
    bool paused_{false};
    bool enabled_indexer_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    SkFont font_;
    std::array<TextInputState, FieldCount> inputs_{};
    std::array<SkRect, FieldCount> fields_{};
    SkRect search_tab_{}, indexers_tab_{}, submit_{}, clear_{}, test_{}, remove_{}, download_{};
    SkRect pause_{}, close_{}, category_box_{}, list_{};
    SkRect sort_box_{}, copy_{}, toggle_{}, new_{}, history_btn_{};
    DropdownState sort_dropdown_;
    DropdownState history_dropdown_;
    std::vector<std::string> history_;
    std::string last_filter_;
    std::size_t filtered_count_{0};
    std::string selected_magnet_;
    std::size_t selected_magnet_count_{0};
    std::uint64_t copied_until_{0};
    bool selected_enabled_{true};
    bool confirm_remove_{false};
    DropdownState dropdown_;
    std::vector<std::pair<std::string, std::string>> categories_;
    std::size_t first_category_{0};
    std::string category_id_;
    ScrollState scroll_;
    std::vector<std::pair<SkRect, std::string>> rows_;
    std::vector<std::string> visible_result_ids_;
    std::string selected_id_;
    std::unordered_set<std::string> selected_result_ids_;
    std::string anchor_result_id_;
    std::optional<SearchDialogAction> action_;
};

} // namespace harbour
