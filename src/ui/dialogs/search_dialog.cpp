#include "ui/dialogs/search_dialog.hpp"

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

void SearchDialog::Open(const SessionSnapshot* snapshot) {
    open_ = true;
    inputs_[Query].placeholder = "Search enabled indexers";
    inputs_[Query].SetText(snapshot ? snapshot->search.active_query : "");
    category_id_ = snapshot ? snapshot->search.active_category : "";
    inputs_[Label].placeholder = "Download category (optional)";
    inputs_[Name].placeholder = "Indexer name";
    inputs_[Url].placeholder = "Torznab URL without API key";
    inputs_[Key].placeholder = "API key";
    SelectTab(false);
}

void SearchDialog::Close() {
    inputs_[Key].SetText({});
    dropdown_.Close();
    open_ = false;
}

void SearchDialog::SelectTab(bool indexers) {
    indexers_ = indexers;
    dropdown_.Close();
    rows_.clear();
    selected_id_.clear();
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
    selected_id_.clear();
    if (indexers_) {
        auto& config = action_.emplace(SearchDialogAction::Type::Add).indexer;
        config.name = inputs_[Name].text;
        config.url = inputs_[Url].text;
        config.api_key = std::move(inputs_[Key].text);
        for (auto field : {Name, Url, Key}) {
            inputs_[field].SetText({});
        }
    } else {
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
    search_tab_ = SkRect::MakeXYWH(0, 0, 148, 34);
    indexers_tab_ = SkRect::MakeXYWH(148, 0, 148, 34);
    DrawClassicTabButton(canvas, search_tab_, "Search", IconId::Search, palette.icon_blue,
                         fonts.body, palette, !indexers_, hovered(search_tab_), false);
    DrawClassicTabButton(canvas, indexers_tab_, "Indexers", IconId::Settings, palette.icon_teal,
                         fonts.body, palette, indexers_, hovered(indexers_tab_), false);

    const float right = width - kPad;
    const float footer = height - 36.0F;
    const bool download_failed = !search.searching && search.status.starts_with("Download failed:");
    const float top = indexers_ ? 144.0F : (download_failed ? 130.0F : 108.0F);
    list_ = SkRect::MakeLTRB(kPad, top, right, std::max(top, footer - 10));
    DrawTable(canvas, fonts, palette, search);
    auto button = [&](SkRect rect, std::string_view label, bool enabled, bool primary = false) {
        DrawToolbarButton(canvas, rect, label, fonts.body, palette, hovered(rect), false, enabled,
                          primary);
    };
    close_ = SkRect::MakeXYWH(right - 80, footer, 80, 28);
    button(close_, "Close", true);
    fields_ = {};
    if (indexers_) {
        const float mid = width * 0.38F;
        fields_[Name] = SkRect::MakeLTRB(kPad, 46, mid - 8, 74);
        fields_[Url] = SkRect::MakeLTRB(mid, 46, right, 74);
        fields_[Key] = SkRect::MakeLTRB(kPad, 82, right - 114, 110);
        submit_ = SkRect::MakeXYWH(right - 106, 82, 106, 28);
        button(submit_, "Add indexer", CanSubmit(), true);
        test_ = SkRect::MakeXYWH(kPad, footer, 88, 28);
        remove_ = SkRect::MakeXYWH(kPad + 96, footer, 88, 28);
        button(test_, "Test", !selected_id_.empty());
        button(remove_, "Remove", !selected_id_.empty());
        DrawTextBox(canvas, "Select an indexer and click Test to discover categories.", fonts.small,
                    palette.text_secondary, SkRect::MakeLTRB(kPad, 114, right, top));
    } else {
        clear_ = SkRect::MakeXYWH(right - 68, 46, 68, 28);
        submit_ = SkRect::MakeXYWH(right - 164, 46, 88, 28);
        const float category_width = std::clamp(width * 0.24F, 112.0F, 240.0F);
        category_box_ = SkRect::MakeXYWH(right - 172 - category_width, 46, category_width, 28);
        fields_[Query] = SkRect::MakeLTRB(kPad, 46, category_box_.left() - 8, 74);
        button(submit_, "Search", CanSubmit(), true);
        button(clear_, "Clear", true);
        download_ = SkRect::MakeXYWH(right - 198, footer, 110, 28);
        pause_ = SkRect::MakeXYWH(right - 318, footer, 112, 28);
        fields_[Label] = SkRect::MakeXYWH(kPad, footer, std::min(250.0F, right - 338), 28);
        DrawCheckbox(canvas, pause_, paused_, "Add paused", fonts.body, palette);
        button(download_, "Download", !selected_id_.empty(), true);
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
            const auto count = search.results.size();
            const auto summary = std::to_string(count) + (count == 1 ? " result for " : " results for ") +
                                 search.active_query;
            DrawTextBox(canvas, summary, fonts.small, palette.text_secondary,
                        SkRect::MakeLTRB(kPad, 78, download_failed ? right : status_left - 12.0F,
                                         108.0F));
        }
        DrawTextBox(canvas, status, fonts.small, palette.text_secondary,
                    SkRect::MakeLTRB(status_left, download_failed ? 105.0F : 78.0F, right, top),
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
            DrawSearchInput(canvas, fields_[i], input, fonts.body, palette, cursor_visible,
                            i == Query);
        }
    }
    if (!indexers_) {
        DrawCategories(canvas, fonts, palette, search, width, height);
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
    const auto count = indexers_ ? search.indexers.size() : search.results.size();
    const auto matches = [&](const auto& item) { return item.id == selected_id_; };
    if (!(indexers_ ? std::ranges::any_of(search.indexers, matches)
                    : std::ranges::any_of(search.results, matches))) {
        selected_id_.clear();
    }
    rows_.clear();
    DrawInsetListFrame(canvas, list_, palette);
    const auto body = list_.makeInset(2, 2);
    scroll_.SetBounds(kRowHeight * static_cast<float>(count), std::max(0.0F, body.height()));
    canvas->save();
    canvas->clipRect(body);
    const auto first = static_cast<std::size_t>(scroll_.offset_y / kRowHeight);
    for (auto i = first; i < count; ++i) {
        const float y = body.top() + static_cast<float>(i) * kRowHeight - scroll_.offset_y;
        if (y >= body.bottom()) {
            break;
        }
        const auto row =
            SkRect::MakeXYWH(body.left(), y, body.width() - scroll_.ScrollbarInset(), kRowHeight);
        const auto& id = indexers_ ? search.indexers[i].id : search.results[i].id;
        rows_.emplace_back(row, id);
        const bool selected = !id.empty() && id == selected_id_;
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
            const auto& result = search.results[i];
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

void SearchDialog::OnMouseDown(float x, float y) {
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
    if (close_.contains(x, y)) {
        Close();
    } else if (submit_.contains(x, y)) {
        Submit();
    } else if (list_.contains(x, y)) {
        if (!scroll_.BeginScrollbarDrag(Track(), x, y)) {
            for (const auto& [rect, id] : rows_) {
                if (rect.contains(x, y)) {
                    selected_id_ = id;
                    break;
                }
            }
        }
    } else if (indexers_) {
        if (!selected_id_.empty() && test_.contains(x, y)) {
            action_.emplace(SearchDialogAction::Type::Test).id = selected_id_;
        } else if (!selected_id_.empty() && remove_.contains(x, y)) {
            action_.emplace(SearchDialogAction::Type::Remove).id = selected_id_;
            selected_id_.clear();
        }
    } else if (category_box_.contains(x, y)) {
        dropdown_.open = true;
    } else if (clear_.contains(x, y)) {
        inputs_[Query].SetText({});
        category_id_.clear();
        SelectTab(false);
        action_.emplace(SearchDialogAction::Type::Clear);
    } else if (pause_.contains(x, y)) {
        paused_ = !paused_;
    } else if (download_.contains(x, y) && !selected_id_.empty()) {
        auto& action = action_.emplace(SearchDialogAction::Type::Download);
        action.id = selected_id_;
        action.category = inputs_[Label].text;
        action.paused = paused_;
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
    } else {
        scroll_.ScrollBy(-delta * kRowHeight);
    }
}

bool SearchDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                             const TextInputKeyCallbacks& clip) {
    if (dropdown_.open) {
        dropdown_.Close();
        return true;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    if (vk == VK_RETURN) {
        Submit();
        return true;
    }
    if (vk == VK_TAB) {
        if (indexers_) {
            const std::array fields{&inputs_[Name], &inputs_[Url], &inputs_[Key]};
            return CycleTextInputFocus(fields, shift);
        }
        const std::array fields{&inputs_[Query], &inputs_[Label]};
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
        return CursorShape::Hand;
    }
    for (const auto& field : fields_) {
        if (field.contains(x, y)) {
            return CursorShape::IBeam;
        }
    }
    const bool action = indexers_ ? test_.contains(x, y) || remove_.contains(x, y)
                                  : clear_.contains(x, y) || category_box_.contains(x, y) ||
                                        download_.contains(x, y) || pause_.contains(x, y);
    if (action || submit_.contains(x, y) || close_.contains(x, y) || search_tab_.contains(x, y) ||
        indexers_tab_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

} // namespace harbour
