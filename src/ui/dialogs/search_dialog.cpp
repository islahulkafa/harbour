#include "ui/dialogs/search_dialog.hpp"
#include "ui/layout/search_helpers.hpp"

#include <algorithm>
#include <map>

namespace harbour {
namespace {

constexpr float kRowHeight = 42.0F;
constexpr float kPad = DialogMetrics::kMargin;

UiRect Bounds(SkRect rect) noexcept {
    return {rect.left(), rect.top(), rect.width(), rect.height()};
}

} // namespace

void SearchDialog::Open(const SessionSnapshot* snapshot, std::vector<std::string> history) {
    open_ = true;
    history_ = std::move(history);
    history_dropdown_.Close();
    inputs_[Query].placeholder = "Search enabled indexers";
    inputs_[Query].SetText(snapshot ? snapshot->search.active_query : "");
    category_id_ = snapshot ? snapshot->search.active_category : "";
    inputs_[Filter].placeholder = "Filter results...";
    inputs_[Filter].SetText({});
    sort_dropdown_.options = {"Seeders (High-Low)", "Seeders (Low-High)", "Size (Large-Small)",
                              "Size (Small-Large)", "Title (A-Z)",        "Title (Z-A)",
                              "Indexer (A-Z)",      "Indexer (Z-A)"};
    inputs_[Label].placeholder = "Download category (optional)";
    inputs_[Name].placeholder = "Indexer name";
    inputs_[Url].placeholder = "Torznab URL without API key";
    inputs_[Key].placeholder = "API key";
    SelectTab(false);
}

void SearchDialog::Close() {
    inputs_[Key].SetText({});
    dropdown_.Close();
    sort_dropdown_.Close();
    history_dropdown_.Close();
    open_ = false;
}

void SearchDialog::ResetIndexer() {
    selected_id_.clear();
    selected_result_ids_.clear();
    anchor_result_id_.clear();
    selected_enabled_ = true;
    confirm_remove_ = false;
    for (auto field : {Name, Url, Key}) {
        inputs_[field].SetText({});
    }
    inputs_[Key].placeholder = "API key";
}

void SearchDialog::SelectTab(bool indexers) {
    indexers_ = indexers;
    dropdown_.Close();
    sort_dropdown_.Close();
    history_dropdown_.Close();
    rows_.clear();
    visible_result_ids_.clear();
    copied_until_ = 0;
    ResetIndexer();
    scroll_ = {};
    for (auto& input : inputs_) {
        input.Blur();
    }
    inputs_[indexers ? Name : Query].Focus(true);
}

bool SearchDialog::CanSubmit() const {
    if (!indexers_) {
        return enabled_indexer_ &&
               inputs_[Query].text.find_first_not_of(" \t\r\n") != std::string::npos;
    }
    const auto& url = inputs_[Url].text;
    return inputs_[Name].text.find_first_not_of(" \t\r\n") != std::string::npos &&
           (url.starts_with("https://") || url.starts_with("http://")) &&
           url.find_first_of("?#@ \t\r\n") == std::string::npos;
}

void SearchDialog::Submit() {
    if (!CanSubmit()) {
        return;
    }
    scroll_ = {};
    if (indexers_) {
        auto& config = action_.emplace(SearchDialogAction::Type::Add).indexer;
        config.id = selected_id_;
        config.enabled = selected_enabled_;
        config.name = inputs_[Name].text;
        config.url = inputs_[Url].text;
        config.api_key = std::move(inputs_[Key].text);
        ResetIndexer();
    } else {
        copied_until_ = 0;
        selected_id_.clear();
        selected_result_ids_.clear();
        anchor_result_id_.clear();
        PushSearchHistory(history_, inputs_[Query].text);
        auto& action = action_.emplace(SearchDialogAction::Type::Search);
        action.query = inputs_[Query].text;
        action.category = category_id_;
    }
}

void SearchDialog::Draw(SkCanvas* canvas, float width, float height, const DialogFonts& fonts,
                        const ThemePalette& palette, bool cursor_visible,
                        const SessionSnapshot* snapshot) {
    const SearchSnapshot empty{};
    const auto& search = snapshot ? snapshot->search : empty;
    enabled_indexer_ = std::ranges::any_of(search.indexers, &TorznabIndexerConfig::enabled);
    font_ = fonts.body;
    canvas->clear(ToSkColor(palette.bg_surface));
    const auto hovered = [&](SkRect rect) { return rect.contains(mouse_x_, mouse_y_); };
    const SkRect tab_bar = SkRect::MakeXYWH(0.0F, 0.0F, width, 34.0F);
    SkPaint tab_bg;
    tab_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(tab_bar, tab_bg);
    SkPaint tab_sep;
    tab_sep.setColor(ToSkColor(palette.border_subtle));
    canvas->drawLine(0.0F, 33.5F, width, 33.5F, tab_sep);

    search_tab_ = SkRect::MakeXYWH(0, 0, 148, 34);
    indexers_tab_ = SkRect::MakeXYWH(148, 0, 148, 34);
    DrawClassicTabButton(canvas, search_tab_, "Search", IconId::Search, palette.icon_blue,
                         fonts.body, palette, !indexers_, hovered(search_tab_), false);
    DrawClassicTabButton(canvas, indexers_tab_, "Indexers", IconId::Settings, palette.icon_teal,
                         fonts.body, palette, indexers_, hovered(indexers_tab_), false);

    const float right = width - kPad;
    const float footer_top = height - DialogMetrics::kFooterH;
    const float footer = footer_top + ((DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F);
    const bool download_failed = !search.searching && search.status.starts_with("Download failed:");
    const float top = !indexers_ && download_failed ? 166.0F : 144.0F;
    list_ = SkRect::MakeLTRB(kPad, top, right, std::max(top, footer_top - 10.0F));
    DrawTable(canvas, fonts, palette, search);
    auto button = [&](SkRect rect, std::string_view label, bool enabled, bool primary = false) {
        DrawToolbarButton(canvas, rect, label, fonts.body, palette, hovered(rect), false, enabled,
                          primary);
    };
    DrawClassicDialogFooter(canvas, width, height, palette);
    close_ = SkRect::MakeXYWH(right - 88.0F, footer, 88.0F, DialogMetrics::kButtonH);
    button(close_, "Close", true);
    fields_ = {};
    if (indexers_) {
        const float mid = width * 0.38F;
        fields_[Name] = SkRect::MakeLTRB(kPad, 46, mid - 8, 74);
        fields_[Url] = SkRect::MakeLTRB(mid, 46, right, 74);
        fields_[Key] = SkRect::MakeLTRB(kPad, 82, right - 114, 110);
        submit_ = SkRect::MakeXYWH(right - 106, 82, 106, 28);
        const bool editing = !selected_id_.empty();
        button(submit_, editing ? "Save indexer" : "Add indexer", CanSubmit(), true);
        test_ = SkRect::MakeXYWH(kPad, footer, 88, 28);
        remove_ = SkRect::MakeXYWH(kPad + 96, footer, confirm_remove_ ? 120.0F : 88.0F, 28);
        toggle_ = SkRect::MakeXYWH(remove_.right() + 8, footer, 88, 28);
        new_ = SkRect::MakeXYWH(toggle_.right() + 8, footer, 72, 28);
        button(test_, "Test", editing);
        DrawToolbarButton(canvas, remove_, confirm_remove_ ? "Confirm Remove?" : "Remove",
                          fonts.body, palette, editing && remove_.contains(mouse_x_, mouse_y_),
                          false, editing, false, confirm_remove_ && editing);
        button(toggle_, selected_enabled_ ? "Disable" : "Enable", editing);
        if (editing) {
            button(new_, "New", true);
        }
        DrawTextBox(canvas, "Select an indexer and click Test to discover categories.", fonts.small,
                    palette.text_secondary, SkRect::MakeLTRB(kPad, 114, right, top));
    } else {
        clear_ = SkRect::MakeXYWH(right - 68, 46, 68, 28);
        submit_ = SkRect::MakeXYWH(right - 164, 46, 88, 28);
        const float category_width = std::clamp(width * 0.22F, 112.0F, 220.0F);
        category_box_ = SkRect::MakeXYWH(right - 172 - category_width, 46, category_width, 28);
        history_btn_ = SkRect::MakeXYWH(category_box_.left() - 78.0F, 46, 70.0F, 28);
        fields_[Query] = SkRect::MakeLTRB(kPad, 46, history_btn_.left() - 8, 74);
        button(history_btn_, "Recent", !history_.empty());
        button(submit_, "Search", CanSubmit(), true);
        button(clear_, "Clear", true);
        const std::size_t sel_count = selected_result_ids_.size();
        const std::string dl_label =
            sel_count > 1U ? ("Download (" + std::to_string(sel_count) + ")") : "Download";
        const std::string copy_label =
            selected_magnet_count_ > 1U
                ? ("Copy Magnets (" + std::to_string(selected_magnet_count_) + ")")
                : "Copy Magnet";
        const float dl_w = sel_count > 1U ? 124.0F : 110.0F;
        const float copy_w = selected_magnet_count_ > 1U ? 136.0F : 112.0F;
        download_ = SkRect::MakeXYWH(close_.left() - 8.0F - dl_w, footer, dl_w, 28);
        pause_ = SkRect::MakeXYWH(download_.left() - 8.0F - 108.0F, footer, 108.0F, 28);
        sort_box_ = SkRect::MakeXYWH(right - 164, 82, 164, 28);
        fields_[Filter] = SkRect::MakeLTRB(kPad, 82, sort_box_.left() - 8, 110);
        DrawDropdownTrigger(canvas, sort_box_,
                            sort_dropdown_.options[sort_dropdown_.selected_index], fonts.body,
                            palette, hovered(sort_box_), sort_dropdown_.open);
        copy_ = SkRect::MakeXYWH(pause_.left() - 8.0F - copy_w, footer, copy_w, 28);
        button(copy_, copy_label, !selected_magnet_.empty());
        fields_[Label] = SkRect::MakeXYWH(
            kPad, footer, std::max(80.0F, std::min(250.0F, copy_.left() - 8.0F - kPad)), 28);
        DrawCheckbox(canvas, pause_, paused_, "Add paused", fonts.body, palette);
        button(download_, dl_label, sel_count > 0U, true);
        std::string_view status = search.status;
        if (search.searching) {
            status = "Searching...";
        }
        float status_left = kPad;
        if (!enabled_indexer_ && !download_failed) {
            status = "Add an enabled Torznab endpoint on the Indexers tab.";
        } else if (!search.active_query.empty()) {
            if (!download_failed) {
                status_left = right - std::min(220.0F, (right - kPad) * 0.5F);
            }
            const auto count = filtered_count_;
            const auto summary = std::to_string(count) +
                                 (count == 1 ? " result for " : " results for ") +
                                 search.active_query;
            DrawTextBox(
                canvas, summary, fonts.small, palette.text_secondary,
                SkRect::MakeLTRB(kPad, 114, download_failed ? right : status_left - 12.0F, 144.0F));
        }
        if (!download_failed && !search.searching && GetTickCount64() < copied_until_) {
            status = "Magnet copied to clipboard";
        }
        DrawTextBox(canvas, status, fonts.small,
                    download_failed ? palette.status_error : palette.text_secondary,
                    SkRect::MakeLTRB(status_left, download_failed ? 141.0F : 114.0F, right, top),
                    status_left == kPad ? TextAlign::Left : TextAlign::Right);
    }
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        if (fields_[i].isEmpty()) {
            continue;
        }
        auto& input = inputs_[i];
        if (i == Key) {
            TextInputState mask(std::string(input.text.size(), '*'), input.placeholder);
            mask.focused = input.focused;
            mask.cursor = input.cursor;
            mask.anchor = input.anchor;
            mask.scroll_x = input.scroll_x;
            DrawSearchInput(canvas, fields_[i], mask, fonts.body, palette, cursor_visible);
            input.scroll_x = mask.scroll_x;
        } else {
            const bool clr_hov = i == Query && !input.text.empty() &&
                                 SearchInputClearRect(fields_[i]).contains(mouse_x_, mouse_y_);
            DrawSearchInput(canvas, fields_[i], input, fonts.body, palette, cursor_visible,
                            i == Query, true, clr_hov);
        }
    }
    if (!indexers_) {
        DrawCategories(canvas, fonts, palette, search, width, height);
        if (sort_dropdown_.open) {
            LayoutDropdownPopup(sort_dropdown_, Bounds(sort_box_), width, height);
            DrawDropdownPopup(canvas, sort_dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
        }
        if (history_dropdown_.open) {
            history_dropdown_.options = history_;
            history_dropdown_.options.push_back("Clear History");
            history_dropdown_.selected_index = history_dropdown_.options.size();
            LayoutDropdownPopup(history_dropdown_, Bounds(history_btn_), width, height, 24.0F,
                                240.0F);
            DrawDropdownPopup(canvas, history_dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
        }
    }
}

void SearchDialog::DrawCategories(SkCanvas* canvas, const DialogFonts& fonts,
                                  const ThemePalette& palette, const SearchSnapshot& search,
                                  float width, float height) {
    if (!dropdown_.open || categories_.empty()) {
        std::map<std::uint32_t, std::string> names;
        for (const auto& indexer : search.indexers) {
            if (indexer.enabled) {
                for (const auto& category : indexer.categories) {
                    names.try_emplace(category.id, category.name);
                }
            }
        }
        categories_.clear();
        categories_.emplace_back("", "All categories");
        for (const auto& [id, name] : names) {
            categories_.emplace_back(std::to_string(id), name + " (" + std::to_string(id) + ")");
        }
    }
    const auto it = std::ranges::find_if(
        categories_, [&](const auto& item) { return item.first == category_id_; });
    const auto selected =
        it == categories_.end() ? 0U : static_cast<std::size_t>(it - categories_.begin());
    category_id_ = categories_[selected].first;
    DrawDropdownTrigger(canvas, category_box_, categories_[selected].second, fonts.body, palette,
                        category_box_.contains(mouse_x_, mouse_y_), dropdown_.open);
    if (!dropdown_.open) {
        first_category_ = selected;
        return;
    }
    const auto limit = static_cast<std::size_t>(std::max(1.0F, (height - 86) / 24));
    const auto count = std::min(categories_.size(), limit);
    first_category_ = std::min(first_category_, categories_.size() - count);
    dropdown_.options.clear();
    for (std::size_t i = 0; i < count; ++i) {
        dropdown_.options.push_back(categories_[first_category_ + i].second);
    }
    dropdown_.selected_index = selected >= first_category_ ? selected - first_category_ : count;
    LayoutDropdownPopup(dropdown_, Bounds(category_box_), width, height, 24, 230);
    DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
}

void SearchDialog::DrawTable(SkCanvas* canvas, const DialogFonts& fonts,
                             const ThemePalette& palette, const SearchSnapshot& search) {
    std::vector<std::size_t> order;
    selected_magnet_.clear();
    selected_magnet_count_ = 0U;
    visible_result_ids_.clear();
    if (indexers_) {
        if (!selected_id_.empty() &&
            std::ranges::find(search.indexers, selected_id_, &TorznabIndexerConfig::id) ==
                search.indexers.end()) {
            ResetIndexer();
        }
    } else {
        if (last_filter_ != inputs_[Filter].text) {
            last_filter_ = inputs_[Filter].text;
            scroll_ = {};
        }
        using Sort = SearchSortColumn;
        constexpr std::array columns{Sort::Seeders, Sort::Seeders, Sort::Size,    Sort::Size,
                                     Sort::Title,   Sort::Title,   Sort::Indexer, Sort::Indexer};
        constexpr std::array ascending{false, true, false, true, true, false, true, false};
        const auto sort = sort_dropdown_.selected_index;
        order = FilterAndSortSearchResults(search.results, last_filter_, columns[sort],
                                           ascending[sort]);
        filtered_count_ = order.size();
        visible_result_ids_.reserve(order.size());
        std::unordered_set<std::string> visible_set;
        visible_set.reserve(order.size());
        std::vector<std::size_t> selected_order_indices;
        for (const std::size_t idx : order) {
            const auto& rid = search.results[idx].id;
            visible_result_ids_.push_back(rid);
            visible_set.insert(rid);
            if (selected_result_ids_.contains(rid)) {
                selected_order_indices.push_back(idx);
            }
        }
        std::erase_if(selected_result_ids_,
                      [&](const std::string& rid) { return !visible_set.contains(rid); });
        if (!selected_id_.empty() && !visible_set.contains(selected_id_)) {
            selected_id_ =
                selected_result_ids_.empty() ? std::string{} : *selected_result_ids_.begin();
        }
        if (!selected_order_indices.empty()) {
            selected_magnet_ =
                BuildMagnetListFromSearchResults(search.results, selected_order_indices);
            for (const std::size_t idx : selected_order_indices) {
                if (!BuildMagnetUriFromSearchResult(search.results[idx]).empty()) {
                    ++selected_magnet_count_;
                }
            }
        }
    }
    const auto count = indexers_ ? search.indexers.size() : order.size();
    rows_.clear();
    DrawInsetListFrame(canvas, list_, palette);
    const auto body = list_.makeInset(2, 2);
    scroll_.SetBounds(kRowHeight * static_cast<float>(count), std::max(0.0F, body.height()));
    canvas->save();
    canvas->clipRect(body);
    if (count == 0U) {
        const std::string_view empty_msg =
            indexers_
                ? "No Torznab indexers configured yet."
                : (search.searching ? "Searching enabled indexers..." : "No results to display.");
        DrawTextBox(canvas, empty_msg, fonts.body, palette.text_muted, body, TextAlign::Center,
                    true);
    }
    const auto first = static_cast<std::size_t>(scroll_.offset_y / kRowHeight);
    for (auto i = first; i < count; ++i) {
        const float y = body.top() + static_cast<float>(i) * kRowHeight - scroll_.offset_y;
        if (y >= body.bottom()) {
            break;
        }
        const auto row =
            SkRect::MakeXYWH(body.left(), y, body.width() - scroll_.ScrollbarInset(), kRowHeight);
        const auto& id = indexers_ ? search.indexers[i].id : search.results[order[i]].id;
        rows_.emplace_back(row, id);
        const bool selected =
            !id.empty() && (indexers_ ? (id == selected_id_) : selected_result_ids_.contains(id));
        if (selected || row.contains(mouse_x_, mouse_y_)) {
            SkPaint bg;
            bg.setColor(ToSkColor(selected ? palette.bg_selected : palette.bg_elevated));
            canvas->drawRect(row, bg);
        }
        const auto text = selected ? palette.text_on_accent : palette.text_primary;
        const auto muted = selected ? palette.text_on_accent : palette.text_secondary;
        const float left = row.left() + 8;
        const float right = row.right() - 8;
        if (indexers_) {
            const auto& item = search.indexers[i];
            DrawTextBox(canvas, item.name, fonts.body, text,
                        SkRect::MakeLTRB(left, y + 2, right - 175, y + 22));
            std::string state = item.enabled ? "Enabled" : "Disabled";
            state += item.has_api_key ? ", key stored" : ", no key";
            DrawTextBox(canvas, state, fonts.small, muted,
                        SkRect::MakeLTRB(right - 170, y + 2, right, y + 22), TextAlign::Right);
            DrawTextBox(canvas, item.last_status, fonts.small, muted,
                        SkRect::MakeLTRB(left, y + 22, right, y + 40));
        } else {
            const auto& result = search.results[order[i]];
            DrawTextBox(canvas, result.title, fonts.body, text,
                        SkRect::MakeLTRB(left, y + 2, right - 110, y + 22));
            DrawTextBox(canvas, FormatBytes(result.size_bytes), fonts.body, text,
                        SkRect::MakeLTRB(right - 105, y + 2, right, y + 22), TextAlign::Right);
            std::string details = result.indexer_name;
            if (result.download_volume_factor == 0.0) {
                details += "  Freeleech";
            }
            details += "  " + result.category + "  " + result.published;
            DrawTextBox(canvas, details, fonts.small, muted,
                        SkRect::MakeLTRB(left, y + 22, right - 180, y + 40));
            DrawTextBox(canvas,
                        std::to_string(result.seeders) + " seeds / " +
                            std::to_string(result.peers) + " peers",
                        fonts.small, muted, SkRect::MakeLTRB(right - 175, y + 22, right, y + 40),
                        TextAlign::Right);
        }
    }
    canvas->restore();
    DrawScrollbar(canvas, list_, scroll_, mouse_x_, mouse_y_, palette);
}

UiRect SearchDialog::Track() const noexcept {
    return ScrollState::ScrollbarTrackRect(Bounds(list_));
}

void SearchDialog::Download() {
    auto& action = action_.emplace(SearchDialogAction::Type::Download);
    for (const auto& id : visible_result_ids_) {
        if (selected_result_ids_.contains(id)) {
            action.ids.push_back(id);
        }
    }
    if (action.ids.empty() && !selected_id_.empty()) {
        action.ids.push_back(selected_id_);
    }
    if (!action.ids.empty()) {
        action.id = action.ids.front();
    }
    action.category = inputs_[Label].text;
    action.paused = paused_;
    copied_until_ = 0;
}

void SearchDialog::OnDoubleClick(float x, float y) {
    if (indexers_ || dropdown_.open || sort_dropdown_.open || history_dropdown_.open ||
        !list_.contains(x, y)) {
        return;
    }
    for (const auto& [rect, id] : rows_) {
        if (rect.contains(x, y) && !id.empty() && selected_result_ids_.contains(id)) {
            Download();
            return;
        }
    }
}

void SearchDialog::OnMouseDown(float x, float y, const SessionSnapshot* snapshot, HWND owner,
                               bool ctrl, bool shift) {
    if (history_dropdown_.open) {
        if (auto item = history_dropdown_.HitTestItem(x, y)) {
            if (*item < history_.size()) {
                inputs_[Query].SetText(history_[*item]);
                history_dropdown_.Close();
                Submit();
                return;
            }
            if (*item == history_.size()) {
                history_.clear();
                action_.emplace(SearchDialogAction::Type::ClearHistory);
            }
        }
        history_dropdown_.Close();
        return;
    }
    if (sort_dropdown_.open) {
        if (auto item = sort_dropdown_.HitTestItem(x, y)) {
            sort_dropdown_.selected_index = *item;
            scroll_ = {};
        }
        sort_dropdown_.Close();
        return;
    }
    if (dropdown_.open) {
        if (auto item = dropdown_.HitTestItem(x, y);
            item && first_category_ + *item < categories_.size()) {
            category_id_ = categories_[first_category_ + *item].first;
        }
        dropdown_.Close();
        return;
    }
    if (search_tab_.contains(x, y) || indexers_tab_.contains(x, y)) {
        SelectTab(indexers_tab_.contains(x, y));
        return;
    }
    for (auto& input : inputs_) {
        input.Blur();
    }
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        if (!fields_[i].contains(x, y)) {
            continue;
        }
        auto& input = inputs_[i];
        if (i == Query && !input.text.empty() && SearchInputClearRect(fields_[i]).contains(x, y)) {
            input.SetText({});
            input.Focus();
        } else if (i == Key) {
            input.Focus(true);
        } else {
            (void)HandleTextInputMouseDown(input, fields_[i], font_, x, y, i == Query);
        }
        return;
    }
    const auto find_indexer = [&](const std::string& id) -> const TorznabIndexerConfig* {
        if (!snapshot) {
            return nullptr;
        }
        const auto& entries = snapshot->search.indexers;
        const auto it = std::ranges::find(entries, id, &TorznabIndexerConfig::id);
        return it != entries.end() ? &*it : nullptr;
    };
    if (close_.contains(x, y)) {
        Close();
    } else if (submit_.contains(x, y)) {
        Submit();
    } else if (list_.contains(x, y)) {
        if (!scroll_.BeginScrollbarDrag(Track(), x, y)) {
            for (const auto& [rect, id] : rows_) {
                if (rect.contains(x, y)) {
                    if (indexers_) {
                        const auto* item = find_indexer(id);
                        if (!item) {
                            return;
                        }
                        inputs_[Name].SetText(item->name);
                        inputs_[Url].SetText(item->url);
                        inputs_[Key].SetText({});
                        inputs_[Key].placeholder = "API key (leave blank to keep stored)";
                        selected_enabled_ = item->enabled;
                        selected_id_ = id;
                    } else if (shift && !anchor_result_id_.empty()) {
                        const auto it_a = std::ranges::find(visible_result_ids_, anchor_result_id_);
                        const auto it_b = std::ranges::find(visible_result_ids_, id);
                        if (it_a != visible_result_ids_.end() &&
                            it_b != visible_result_ids_.end()) {
                            const auto [lo, hi] = ComputeAnchorSelectionRange(
                                static_cast<std::size_t>(it_a - visible_result_ids_.begin()),
                                static_cast<std::size_t>(it_b - visible_result_ids_.begin()));
                            if (!ctrl) {
                                selected_result_ids_.clear();
                            }
                            for (std::size_t k = lo; k <= hi; ++k) {
                                selected_result_ids_.insert(visible_result_ids_[k]);
                            }
                            selected_id_ = id;
                        }
                    } else if (ctrl) {
                        if (selected_result_ids_.contains(id)) {
                            selected_result_ids_.erase(id);
                            selected_id_ = selected_result_ids_.empty()
                                               ? std::string{}
                                               : *selected_result_ids_.begin();
                        } else {
                            selected_result_ids_.insert(id);
                            selected_id_ = id;
                            anchor_result_id_ = id;
                        }
                    } else {
                        selected_result_ids_.clear();
                        selected_result_ids_.insert(id);
                        selected_id_ = id;
                        anchor_result_id_ = id;
                    }
                    selected_magnet_.clear();
                    confirm_remove_ = false;
                    break;
                }
            }
        }
    } else if (indexers_) {
        if (!selected_id_.empty() && test_.contains(x, y)) {
            action_.emplace(SearchDialogAction::Type::Test).id = selected_id_;
        } else if (!selected_id_.empty() && remove_.contains(x, y)) {
            if (!confirm_remove_) {
                confirm_remove_ = true;
            } else {
                confirm_remove_ = false;
                action_.emplace(SearchDialogAction::Type::Remove).id = selected_id_;
                ResetIndexer();
            }
            return;
        } else if (!selected_id_.empty() && new_.contains(x, y)) {
            ResetIndexer();
            inputs_[Name].Focus();
        } else if (!selected_id_.empty() && toggle_.contains(x, y)) {
            if (const auto* item = find_indexer(selected_id_)) {
                auto& config = action_.emplace(SearchDialogAction::Type::Add).indexer;
                config.id = item->id;
                config.name = item->name;
                config.url = item->url;
                selected_enabled_ = !selected_enabled_;
                config.enabled = selected_enabled_;
            }
        }
    } else if (history_btn_.contains(x, y) && !history_.empty()) {
        history_dropdown_.open = true;
    } else if (sort_box_.contains(x, y)) {
        sort_dropdown_.open = true;
    } else if (category_box_.contains(x, y)) {
        dropdown_.open = true;
    } else if (clear_.contains(x, y)) {
        inputs_[Query].SetText({});
        inputs_[Filter].SetText({});
        category_id_.clear();
        SelectTab(false);
        action_.emplace(SearchDialogAction::Type::Clear);
    } else if (pause_.contains(x, y)) {
        paused_ = !paused_;
    } else if (copy_.contains(x, y) && !selected_magnet_.empty()) {
        Win32Window::SetClipboardText(owner, selected_magnet_);
        if (Win32Window::GetClipboardText(owner) == selected_magnet_) {
            copied_until_ = GetTickCount64() + 2500;
        }
    } else if (download_.contains(x, y) && !selected_result_ids_.empty()) {
        Download();
    }
}

bool SearchDialog::OnMouseMove(float x, float y) {
    mouse_x_ = x;
    mouse_y_ = y;
    if (scroll_.scrollbar_dragging) {
        scroll_.UpdateScrollbarDrag(Track(), y);
    }
    for (std::size_t i = 0; i < inputs_.size(); ++i) {
        if (inputs_[i].mouse_selecting) {
            (void)HandleTextInputMouseMove(inputs_[i], fields_[i], font_, x, i == Query);
        }
    }
    return true;
}

void SearchDialog::OnMouseUp() {
    scroll_.EndScrollbarDrag();
    for (auto& input : inputs_) {
        input.mouse_selecting = false;
    }
}

void SearchDialog::OnMouseWheel(float delta) {
    if (dropdown_.open) {
        if (delta < 0 && first_category_ + dropdown_.options.size() < categories_.size()) {
            ++first_category_;
        } else if (delta > 0 && first_category_ > 0) {
            --first_category_;
        }
    } else if (list_.contains(mouse_x_, mouse_y_)) {
        scroll_.ScrollBy(-delta * kRowHeight);
    }
}

bool SearchDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                             const TextInputKeyCallbacks& clip) {
    if (dropdown_.open || sort_dropdown_.open || history_dropdown_.open) {
        dropdown_.Close();
        sort_dropdown_.Close();
        history_dropdown_.Close();
        return true;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        if (!inputs_[Filter].focused) {
            Submit();
        }
        return true;
    }
    if (vk == VK_TAB) {
        if (indexers_) {
            const std::array fields{&inputs_[Name], &inputs_[Url], &inputs_[Key]};
            return CycleTextInputFocus(fields, shift);
        }
        const std::array fields{&inputs_[Query], &inputs_[Filter], &inputs_[Label]};
        return CycleTextInputFocus(fields, shift);
    }
    for (auto& input : inputs_) {
        if (input.focused) {
            if (&input == &inputs_[Key]) {
                return HandleTextInputKey(input, vk, ctrl, shift, {clip.get_clipboard, {}});
            }
            return HandleTextInputKey(input, vk, ctrl, shift, clip);
        }
    }
    if (!indexers_ && ctrl && vk == 'A' && !visible_result_ids_.empty()) {
        selected_result_ids_.clear();
        for (const auto& rid : visible_result_ids_) {
            selected_result_ids_.insert(rid);
        }
        selected_id_ = visible_result_ids_.front();
        anchor_result_id_ = selected_id_;
        return true;
    }
    return false;
}

bool SearchDialog::OnChar(std::uint32_t codepoint) {
    if (codepoint < 32 || codepoint == 127) {
        return false;
    }
    for (auto& input : inputs_) {
        if (input.focused) {
            input.InsertChar(codepoint);
            return true;
        }
    }
    return false;
}

CursorShape SearchDialog::CursorForPoint(float x, float y) const noexcept {
    if (dropdown_.open) {
        return (dropdown_.HitTestItem(x, y).has_value() || dropdown_.trigger_rect.Contains(x, y))
                   ? CursorShape::Hand
                   : CursorShape::Arrow;
    }
    if (sort_dropdown_.open) {
        return (sort_dropdown_.HitTestItem(x, y).has_value() ||
                sort_dropdown_.trigger_rect.Contains(x, y))
                   ? CursorShape::Hand
                   : CursorShape::Arrow;
    }
    if (history_dropdown_.open) {
        return (history_dropdown_.HitTestItem(x, y).has_value() ||
                history_dropdown_.trigger_rect.Contains(x, y))
                   ? CursorShape::Hand
                   : CursorShape::Arrow;
    }
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        if (!fields_[i].isEmpty() && fields_[i].contains(x, y)) {
            if (i == Query && !inputs_[Query].text.empty() &&
                SearchInputClearRect(fields_[i]).contains(x, y)) {
                return CursorShape::Hand;
            }
            return CursorShape::IBeam;
        }
    }
    const bool has_sel_id = !selected_id_.empty();
    const bool has_res_sel = !selected_result_ids_.empty();
    const bool has_mag = !selected_magnet_.empty();
    const bool can_search = enabled_indexer_ && !inputs_[Query].text.empty();
    const bool action =
        indexers_
            ? ((has_sel_id && (test_.contains(x, y) || remove_.contains(x, y) ||
                               toggle_.contains(x, y) || new_.contains(x, y))) ||
               (CanSubmit() && submit_.contains(x, y)))
            : (clear_.contains(x, y) || category_box_.contains(x, y) || sort_box_.contains(x, y) ||
               (!history_.empty() && history_btn_.contains(x, y)) || pause_.contains(x, y) ||
               (can_search && submit_.contains(x, y)) || (has_mag && copy_.contains(x, y)) ||
               (has_res_sel && download_.contains(x, y)));
    if (action || close_.contains(x, y) || search_tab_.contains(x, y) ||
        indexers_tab_.contains(x, y) || (!rows_.empty() && list_.contains(x, y))) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

} // namespace harbour
