#include "ui/dialogs/rss_dialog.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

namespace harbour {

namespace {

constexpr float kFeedRowH = 42.0F;
constexpr float kArticleRowH = 40.0F;
constexpr float kRuleRowH = 34.0F;

} // namespace

void RssDialog::Open(const SessionSnapshot* snap) {
    open_ = true;
    status_error_.clear();
    feed_url_input_.placeholder = "https://example.com/feed.xml";
    feed_interval_input_.SetText("15");
    feed_interval_input_.placeholder = "15";
    rule_name_input_.placeholder = "Rule name";
    must_contain_input_.placeholder = "Keywords or regex (must contain)";
    must_not_contain_input_.placeholder = "Exclude keywords";
    category_input_.placeholder = "Optional category";
    save_path_input_.placeholder = "Optional save folder";
    BlurAllInputs();
    SyncFromSnapshot(snap);
}

void RssDialog::BlurAllInputs() noexcept {
    feed_url_input_.Blur();
    feed_interval_input_.Blur();
    rule_name_input_.Blur();
    must_contain_input_.Blur();
    must_not_contain_input_.Blur();
    category_input_.Blur();
    save_path_input_.Blur();
    article_filter_input_.Blur();
    rule_feed_dropdown_.Close();
}

bool RssDialog::AnyInputFocused() const noexcept {
    return feed_url_input_.focused || feed_interval_input_.focused ||
           article_filter_input_.focused || rule_name_input_.focused ||
           must_contain_input_.focused || must_not_contain_input_.focused ||
           category_input_.focused || save_path_input_.focused;
}

bool RssDialog::IsDownloadableArticle(const RssArticle& art) noexcept {
    if (art.torrent_url.empty()) {
        return false;
    }
    std::string lower = art.torrent_url;
    for (char& ch : lower) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return lower.starts_with("magnet:") || lower.find(".torrent") != std::string::npos;
}

const RssArticle* RssDialog::SelectedArticle() const noexcept {
    if (selected_feed_url_.empty() || selected_article_guid_.empty()) {
        return nullptr;
    }
    for (const auto& f : feeds_) {
        if (f.url != selected_feed_url_) {
            continue;
        }
        for (const auto& a : f.articles) {
            if (a.guid == selected_article_guid_) {
                return &a;
            }
        }
    }
    return nullptr;
}

void RssDialog::QueueDownloadSelectedArticle() {
    if (!selected_feed_url_.empty() && !selected_article_guid_.empty()) {
        RssDialogAction act;
        act.type = RssDialogAction::Type::DownloadArticle;
        act.feed_url = selected_feed_url_;
        act.guid = selected_article_guid_;
        pending_actions_.push_back(std::move(act));
    }
}

void RssDialog::QueueOpenSelectedArticle() {
    if (const auto* art = SelectedArticle(); art != nullptr && !art->torrent_url.empty()) {
        RssDialogAction act;
        act.type = RssDialogAction::Type::OpenUrl;
        act.text = art->torrent_url;
        pending_actions_.push_back(std::move(act));
    }
}

void RssDialog::QueueCopySelectedArticleUrl() {
    if (const auto* art = SelectedArticle(); art != nullptr && !art->torrent_url.empty()) {
        RssDialogAction act;
        act.type = RssDialogAction::Type::CopyText;
        act.text = art->torrent_url;
        pending_actions_.push_back(std::move(act));
    }
}

void RssDialog::QueueToggleSelectedArticleDownloaded() {
    if (const auto* art = SelectedArticle(); art != nullptr) {
        RssDialogAction act;
        act.type = RssDialogAction::Type::SetArticleDownloaded;
        act.feed_url = selected_feed_url_;
        act.guid = art->guid;
        act.downloaded = !art->downloaded;
        pending_actions_.push_back(std::move(act));
    }
}

void RssDialog::StartRuleFromSelectedArticle() {
    const auto* art = SelectedArticle();
    if (art == nullptr) {
        return;
    }
    ClearRuleEditor();
    rule_name_input_.SetText(art->title.size() > 48U ? art->title.substr(0, 48U) : art->title);
    must_contain_input_.SetText(art->title);
    rule_feed_dropdown_.selected_index = 0;
    for (std::size_t i = 0; i < feeds_.size(); ++i) {
        if (feeds_[i].url == selected_feed_url_) {
            rule_feed_dropdown_.selected_index = i + 1;
            break;
        }
    }
    active_tab_ = 1;
    BlurAllInputs();
    rule_name_input_.Focus();
    status_error_.clear();
}

void RssDialog::ClearRuleEditor() {
    selected_rule_name_.clear();
    rule_name_input_.SetText("");
    must_contain_input_.SetText("");
    must_not_contain_input_.SetText("");
    category_input_.SetText("");
    save_path_input_.SetText("");
    rule_enabled_ = true;
    rule_use_regex_ = false;
    rule_smart_episode_ = false;
    rule_add_paused_ = false;
    rule_feed_dropdown_.selected_index = 0;
}

void RssDialog::LoadRuleIntoEditor(const RssRule& rule) {
    selected_rule_name_ = rule.name;
    rule_name_input_.SetText(rule.name);
    must_contain_input_.SetText(rule.must_contain);
    must_not_contain_input_.SetText(rule.must_not_contain);
    category_input_.SetText(rule.category);
    save_path_input_.SetText(rule.save_path);
    rule_enabled_ = rule.enabled;
    rule_use_regex_ = rule.use_regex;
    rule_smart_episode_ = rule.smart_episode_filter;
    rule_add_paused_ = rule.add_paused;

    rule_feed_dropdown_.selected_index = 0;
    for (std::size_t i = 0; i < feeds_.size(); ++i) {
        if (feeds_[i].url == rule.feed_url) {
            rule_feed_dropdown_.selected_index = i + 1;
            break;
        }
    }
}

void RssDialog::SyncFromSnapshot(const SessionSnapshot* snap) {
    if (snap == nullptr) {
        return;
    }
    feeds_ = snap->rss.feeds;
    rules_ = snap->rss.rules;

    if (selected_feed_url_.empty() && !feeds_.empty()) {
        selected_feed_url_ = feeds_.front().url;
    } else if (!selected_feed_url_.empty()) {
        const bool exists = std::any_of(feeds_.begin(), feeds_.end(),
                                        [&](const auto& f) { return f.url == selected_feed_url_; });
        if (!exists) {
            selected_feed_url_ = feeds_.empty() ? std::string{} : feeds_.front().url;
            selected_article_guid_.clear();
        }
    }

    std::vector<std::string> feed_opts;
    feed_opts.reserve(feeds_.size() + 1);
    feed_opts.emplace_back("All Feeds");
    for (const auto& f : feeds_) {
        feed_opts.push_back(f.name.empty() ? f.url : f.name);
    }
    const std::size_t prev_sel = rule_feed_dropdown_.selected_index;
    rule_feed_dropdown_.options = std::move(feed_opts);
    rule_feed_dropdown_.selected_index =
        prev_sel < rule_feed_dropdown_.options.size() ? prev_sel : 0;
}

void RssDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                     const ThemePalette& palette, bool cursor_visible,
                     const SessionSnapshot* snap) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    SyncFromSnapshot(snap);
    win_w_ = win_w;
    win_h_ = win_h;
    input_font_ = fonts.body;

    canvas->clear(ToSkColor(palette.bg_surface));

    constexpr float kTabStripH = 34.0F;
    const SkRect tab_strip = SkRect::MakeXYWH(0.0F, 0.0F, win_w, kTabStripH);
    SkPaint strip_bg;
    strip_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(tab_strip, strip_bg);

    SkPaint strip_line;
    strip_line.setColor(ToSkColor(palette.border_strong));
    strip_line.setStrokeWidth(1.0F);
    canvas->drawLine(0.0F, kTabStripH, win_w, kTabStripH, strip_line);

    const std::array<std::string_view, 2> tab_labels{"Feeds & Articles", "Auto-Download Rules"};
    const std::array<IconId, 2> tab_icons{IconId::Activity, IconId::Settings};
    const std::array<ColorRgba, 2> tab_colors{palette.icon_blue, palette.icon_teal};
    float tab_x = 0.0F;
    for (std::size_t i = 0; i < tab_labels.size(); ++i) {
        const float text_w = fonts.body.measureText(tab_labels[i].data(), tab_labels[i].size(),
                                                    SkTextEncoding::kUTF8);
        const float tab_w = std::max(148.0F, text_w + 46.0F);
        tab_rects_[i] = SkRect::MakeXYWH(tab_x, 0.0F, tab_w, kTabStripH);
        const bool is_active = (active_tab_ == i);
        const bool is_hovered = (hovered_tab_.has_value() && *hovered_tab_ == i);
        DrawClassicTabButton(canvas, tab_rects_[i], tab_labels[i], tab_icons[i], tab_colors[i],
                             fonts.body, palette, is_active, is_hovered, false);
        tab_x += tab_w;
    }

    const float pad = DialogMetrics::kMargin;
    const float body_top = kTabStripH + pad;
    const float footer_top = win_h - DialogMetrics::kFooterH;
    const float body_h = std::max(120.0F, footer_top - body_top - pad);

    feed_row_rects_.clear();
    feed_row_urls_.clear();
    article_row_rects_.clear();
    article_row_guids_.clear();
    rule_row_rects_.clear();
    rule_row_names_.clear();

    if (active_tab_ == 0) {
        const float top_row_y = body_top;
        const float refresh_all_w = 94.0F;
        const float add_btn_w = 88.0F;
        const float interval_w = 68.0F;
        const float interval_lbl_w = 88.0F;
        const float url_lbl_w = 64.0F;
        const float gap = 8.0F;

        refresh_all_btn_ = SkRect::MakeXYWH(win_w - pad - refresh_all_w, top_row_y, refresh_all_w,
                                            DialogMetrics::kInputH);
        add_feed_btn_ = SkRect::MakeXYWH(refresh_all_btn_.left() - gap - add_btn_w, top_row_y,
                                         add_btn_w, DialogMetrics::kInputH);
        feed_interval_rect_ = SkRect::MakeXYWH(add_feed_btn_.left() - gap - interval_w, top_row_y,
                                               interval_w, DialogMetrics::kInputH);
        const SkRect interval_lbl_rect =
            SkRect::MakeXYWH(feed_interval_rect_.left() - 4.0F - interval_lbl_w, top_row_y,
                             interval_lbl_w, DialogMetrics::kInputH);
        const SkRect url_lbl_rect =
            SkRect::MakeXYWH(pad, top_row_y, url_lbl_w, DialogMetrics::kInputH);
        feed_url_rect_ = SkRect::MakeXYWH(
            url_lbl_rect.right() + 4.0F, top_row_y,
            std::max(120.0F, interval_lbl_rect.left() - gap - (url_lbl_rect.right() + 4.0F)),
            DialogMetrics::kInputH);

        DrawTextBox(canvas, "Feed URL:", fonts.body, palette.text_secondary, url_lbl_rect);
        DrawSearchInput(canvas, feed_url_rect_, feed_url_input_, fonts.body, palette,
                        cursor_visible, false, true, false);
        DrawTextBox(canvas, "Refresh (min):", fonts.body, palette.text_secondary,
                    interval_lbl_rect);
        DrawSearchInput(canvas, feed_interval_rect_, feed_interval_input_, fonts.body, palette,
                        cursor_visible, false, true, false);
        DrawToolbarButton(canvas, add_feed_btn_, "Add Feed", fonts.body, palette,
                          add_feed_btn_.contains(mouse_x_, mouse_y_), false, true, true);
        DrawToolbarButton(canvas, refresh_all_btn_, "Refresh All", fonts.body, palette,
                          refresh_all_btn_.contains(mouse_x_, mouse_y_), false, !feeds_.empty(),
                          false);

        const float panes_y = top_row_y + 38.0F;
        const float panes_h = std::max(100.0F, body_top + body_h - panes_y);
        const float left_w = 240.0F;
        const float btn_row_h = 28.0F;

        feeds_list_rect_ = SkRect::MakeXYWH(pad, panes_y, left_w, panes_h - btn_row_h - 8.0F);
        DrawInsetListFrame(canvas, feeds_list_rect_, palette);

        feeds_scroll_.SetBounds(static_cast<float>(feeds_.size()) * kFeedRowH,
                                feeds_list_rect_.height() - 4.0F);

        canvas->save();
        canvas->clipRect(feeds_list_rect_.makeInset(2.0F, 2.0F));
        if (feeds_.empty()) {
            DrawTextBox(canvas, "No RSS feeds", fonts.small, palette.text_muted, feeds_list_rect_,
                        TextAlign::Center, true);
        }
        for (std::size_t i = 0; i < feeds_.size(); ++i) {
            const float ry = feeds_list_rect_.top() + 2.0F + (static_cast<float>(i) * kFeedRowH) -
                             feeds_scroll_.offset_y;
            if (ry + kFeedRowH < feeds_list_rect_.top() || ry > feeds_list_rect_.bottom()) {
                continue;
            }
            const SkRect row = SkRect::MakeXYWH(feeds_list_rect_.left() + 2.0F, ry,
                                                feeds_list_rect_.width() - 4.0F, kFeedRowH);
            const bool selected = feeds_[i].url == selected_feed_url_;
            const bool hovered = row.contains(mouse_x_, mouse_y_);
            if (selected || hovered) {
                SkPaint bg;
                bg.setColor(ToSkColor(selected ? palette.bg_selected : palette.bg_elevated));
                canvas->drawRect(row, bg);
            }
            const std::string title = feeds_[i].name.empty() ? feeds_[i].url : feeds_[i].name;
            const float feed_sb = feeds_scroll_.ScrollbarInset(10.0F);
            DrawTextBox(canvas, title, fonts.body,
                        selected ? palette.text_on_accent : palette.text_primary,
                        SkRect::MakeXYWH(row.left() + 8.0F, row.top() + 3.0F,
                                         row.width() - 16.0F - feed_sb, 18.0F));
            std::string sub = feeds_[i].updating ? "Updating..." : feeds_[i].status;
            if (sub.empty()) {
                sub = std::to_string(feeds_[i].articles.size()) + " items";
            }
            DrawTextBox(canvas, sub, fonts.small,
                        selected ? palette.text_on_accent : palette.text_muted,
                        SkRect::MakeXYWH(row.left() + 8.0F, row.top() + 22.0F,
                                         row.width() - 16.0F - feed_sb, 16.0F));
            feed_row_rects_.push_back(row);
            feed_row_urls_.push_back(feeds_[i].url);
        }
        DrawScrollbar(canvas, feeds_list_rect_, feeds_scroll_, mouse_x_, mouse_y_, palette);
        canvas->restore();

        const float half_btn_w = (left_w - 8.0F) * 0.5F;
        refresh_feed_btn_ =
            SkRect::MakeXYWH(pad, feeds_list_rect_.bottom() + 8.0F, half_btn_w, btn_row_h);
        remove_feed_btn_ =
            SkRect::MakeXYWH(refresh_feed_btn_.right() + 8.0F, feeds_list_rect_.bottom() + 8.0F,
                             half_btn_w, btn_row_h);
        const bool has_feed = !selected_feed_url_.empty();
        DrawToolbarButton(canvas, refresh_feed_btn_, "Refresh", fonts.body, palette,
                          refresh_feed_btn_.contains(mouse_x_, mouse_y_), false, has_feed, false);
        DrawToolbarButton(canvas, remove_feed_btn_, "Remove", fonts.body, palette,
                          remove_feed_btn_.contains(mouse_x_, mouse_y_), false, has_feed, false,
                          true);

        const float right_x = pad + left_w + 12.0F;
        const float right_w = win_w - pad - right_x;
        const float filter_h = 24.0F;
        const float url_preview_h = 18.0F;
        article_filter_rect_ = SkRect::MakeXYWH(right_x, panes_y, right_w, filter_h);
        if (article_filter_input_.placeholder.empty()) {
            article_filter_input_.placeholder = "Filter articles by title or URL...";
        }
        DrawSearchInput(canvas, article_filter_rect_, article_filter_input_, fonts.small, palette,
                        cursor_visible, false, true, false);

        const float list_top = article_filter_rect_.bottom() + 6.0F;
        const float list_h = std::max(60.0F, panes_h - filter_h - 6.0F - url_preview_h - 4.0F -
                                                 btn_row_h - 8.0F);
        articles_list_rect_ = SkRect::MakeXYWH(right_x, list_top, right_w, list_h);
        DrawInsetListFrame(canvas, articles_list_rect_, palette);

        const RssFeedSnapshot* active_feed = nullptr;
        for (const auto& f : feeds_) {
            if (f.url == selected_feed_url_) {
                active_feed = &f;
                break;
            }
        }

        auto contains_ci = [](std::string_view hay, std::string_view needle) {
            if (needle.empty()) {
                return true;
            }
            const auto it = std::search(
                hay.begin(), hay.end(), needle.begin(), needle.end(),
                [](unsigned char a, unsigned char b) {
                    return std::tolower(a) == std::tolower(b);
                });
            return it != hay.end();
        };

        const RssArticle* selected_art = nullptr;
        if (active_feed != nullptr) {
            std::vector<const RssArticle*> filtered;
            filtered.reserve(active_feed->articles.size());
            const std::string_view query = article_filter_input_.text;
            for (const auto& art : active_feed->articles) {
                if (contains_ci(art.title, query) || contains_ci(art.torrent_url, query)) {
                    filtered.push_back(&art);
                    if (art.guid == selected_article_guid_) {
                        selected_art = &art;
                    }
                }
            }

            articles_scroll_.SetBounds(static_cast<float>(filtered.size()) * kArticleRowH,
                                       articles_list_rect_.height() - 4.0F);

            canvas->save();
            canvas->clipRect(articles_list_rect_.makeInset(2.0F, 2.0F));
            if (filtered.empty()) {
                DrawTextBox(canvas,
                            active_feed->articles.empty() ? "No articles in this feed."
                                                          : "No articles match filter.",
                            fonts.small, palette.text_muted, articles_list_rect_,
                            TextAlign::Center, true);
            }
            for (std::size_t i = 0; i < filtered.size(); ++i) {
                const auto& art = *filtered[i];
                const float ry = articles_list_rect_.top() + 2.0F +
                                 (static_cast<float>(i) * kArticleRowH) - articles_scroll_.offset_y;
                if (ry + kArticleRowH < articles_list_rect_.top() ||
                    ry > articles_list_rect_.bottom()) {
                    continue;
                }
                const SkRect row =
                    SkRect::MakeXYWH(articles_list_rect_.left() + 2.0F, ry,
                                     articles_list_rect_.width() - 4.0F, kArticleRowH);
                const bool selected = art.guid == selected_article_guid_;
                const bool hovered = row.contains(mouse_x_, mouse_y_);
                if (selected || hovered) {
                    SkPaint bg;
                    bg.setColor(ToSkColor(selected ? palette.bg_selected : palette.bg_elevated));
                    canvas->drawRect(row, bg);
                }
                const float art_sb = articles_scroll_.ScrollbarInset(10.0F);
                const ColorRgba title_col =
                    selected ? palette.text_on_accent
                             : (art.downloaded ? palette.accent_primary : palette.text_primary);
                DrawTextBox(canvas, art.title, fonts.body, title_col,
                            SkRect::MakeXYWH(row.left() + 8.0F, row.top() + 3.0F,
                                             row.width() - 16.0F - art_sb, 18.0F));
                const bool downloadable = IsDownloadableArticle(art);
                std::string meta = downloadable ? (art.downloaded ? "Downloaded" : "Available")
                                                : (art.downloaded ? "Read" : "Article");
                if (art.size_bytes > 0ULL) {
                    meta += " - " + FormatBytes(art.size_bytes);
                }
                if (!art.published.empty()) {
                    meta += " - " + art.published;
                }
                DrawTextBox(canvas, meta, fonts.small,
                            selected ? palette.text_on_accent : palette.text_muted,
                            SkRect::MakeXYWH(row.left() + 8.0F, row.top() + 21.0F,
                                             row.width() - 16.0F - art_sb, 15.0F));
                article_row_rects_.push_back(row);
                article_row_guids_.push_back(art.guid);
            }
            DrawScrollbar(canvas, articles_list_rect_, articles_scroll_, mouse_x_, mouse_y_,
                          palette);
            canvas->restore();
        } else {
            DrawTextBox(canvas, "Add an RSS feed to browse articles.", fonts.body,
                        palette.text_muted, articles_list_rect_, TextAlign::Center);
        }

        const SkRect url_rect =
            SkRect::MakeXYWH(right_x, articles_list_rect_.bottom() + 4.0F, right_w, url_preview_h);
        const auto now_tp = std::chrono::steady_clock::now();
        if (active_feed != nullptr) {
            if (active_feed->url != last_error_feed_url_) {
                last_error_feed_url_ = active_feed->url;
                last_seen_error_seq_ = active_feed->error_seq;
                temp_url_error_.clear();
            } else if (active_feed->error_seq != last_seen_error_seq_) {
                last_seen_error_seq_ = active_feed->error_seq;
                if (active_feed->status.starts_with("Error:")) {
                    temp_url_error_ = active_feed->status;
                    temp_url_error_until_ = now_tp + std::chrono::seconds(5);
                }
            }
        } else {
            last_error_feed_url_.clear();
            last_seen_error_seq_ = 0;
            temp_url_error_.clear();
        }
        const bool show_temp_error = !temp_url_error_.empty() && now_tp < temp_url_error_until_;
        if (!show_temp_error && !temp_url_error_.empty()) {
            temp_url_error_.clear();
        }
        const std::string url_label =
            show_temp_error
                ? temp_url_error_
                : (selected_art != nullptr
                       ? (selected_art->torrent_url.empty() ? "No link URL"
                                                            : selected_art->torrent_url)
                       : "Select an article to inspect its link.");
        DrawTextBox(canvas, url_label, fonts.small,
                    show_temp_error ? palette.status_error : palette.text_muted, url_rect);

        const float action_y = url_rect.bottom() + 6.0F;
        const float btn_gap = 6.0F;
        const float btn_w = (right_w - btn_gap * 3.0F) / 4.0F;
        const bool has_art = has_feed && selected_art != nullptr;
        const bool has_url = has_art && !selected_art->torrent_url.empty();
        const bool is_downloadable = has_art && IsDownloadableArticle(*selected_art);

        const SkRect primary_btn = SkRect::MakeXYWH(right_x, action_y, btn_w, btn_row_h);
        if (is_downloadable) {
            download_article_btn_ = primary_btn;
            open_article_btn_ = SkRect::MakeEmpty();
            DrawToolbarButton(canvas, download_article_btn_, "Download", fonts.small, palette,
                              download_article_btn_.contains(mouse_x_, mouse_y_), false, true,
                              true);
        } else {
            download_article_btn_ = SkRect::MakeEmpty();
            open_article_btn_ = primary_btn;
            DrawToolbarButton(canvas, open_article_btn_, "Open Link", fonts.small, palette,
                              open_article_btn_.contains(mouse_x_, mouse_y_), false, has_url,
                              false);
        }
        copy_article_btn_ =
            SkRect::MakeXYWH(primary_btn.right() + btn_gap, action_y, btn_w, btn_row_h);
        toggle_read_btn_ =
            SkRect::MakeXYWH(copy_article_btn_.right() + btn_gap, action_y, btn_w, btn_row_h);
        create_rule_btn_ =
            SkRect::MakeXYWH(toggle_read_btn_.right() + btn_gap, action_y, btn_w, btn_row_h);

        DrawToolbarButton(canvas, copy_article_btn_, "Copy URL", fonts.small, palette,
                          copy_article_btn_.contains(mouse_x_, mouse_y_), false, has_url, false);
        const char* toggle_lbl = is_downloadable
                                     ? ((has_art && selected_art->downloaded) ? "Mark Unread"
                                                                              : "Mark Downloaded")
                                     : ((has_art && selected_art->downloaded) ? "Mark Unread"
                                                                              : "Mark Read");
        DrawToolbarButton(canvas, toggle_read_btn_, toggle_lbl, fonts.small, palette,
                          toggle_read_btn_.contains(mouse_x_, mouse_y_), false, has_art, false);
        DrawToolbarButton(canvas, create_rule_btn_, "Create Rule", fonts.small, palette,
                          create_rule_btn_.contains(mouse_x_, mouse_y_), false, has_art, false);
    } else {
        const float left_w = 210.0F;
        const float btn_row_h = 28.0F;
        rules_list_rect_ = SkRect::MakeXYWH(pad, body_top, left_w, body_h - btn_row_h - 8.0F);
        DrawInsetListFrame(canvas, rules_list_rect_, palette);

        rules_scroll_.SetBounds(static_cast<float>(rules_.size()) * kRuleRowH,
                                rules_list_rect_.height() - 4.0F);

        canvas->save();
        canvas->clipRect(rules_list_rect_.makeInset(2.0F, 2.0F));
        if (rules_.empty()) {
            DrawTextBox(canvas, "No auto-download rules", fonts.small, palette.text_muted,
                        rules_list_rect_, TextAlign::Center, true);
        }
        for (std::size_t i = 0; i < rules_.size(); ++i) {
            const float ry = rules_list_rect_.top() + 2.0F + (static_cast<float>(i) * kRuleRowH) -
                             rules_scroll_.offset_y;
            if (ry + kRuleRowH < rules_list_rect_.top() || ry > rules_list_rect_.bottom()) {
                continue;
            }
            const SkRect row = SkRect::MakeXYWH(rules_list_rect_.left() + 2.0F, ry,
                                                rules_list_rect_.width() - 4.0F, kRuleRowH);
            const bool selected = rules_[i].name == selected_rule_name_;
            const bool hovered = row.contains(mouse_x_, mouse_y_);
            if (selected || hovered) {
                SkPaint bg;
                bg.setColor(ToSkColor(selected ? palette.bg_selected : palette.bg_elevated));
                canvas->drawRect(row, bg);
            }
            std::string label = rules_[i].name;
            if (!rules_[i].enabled) {
                label += " (disabled)";
            }
            DrawTextBox(canvas, label, fonts.body,
                        selected ? palette.text_on_accent
                                 : (rules_[i].enabled ? palette.text_primary : palette.text_muted),
                        SkRect::MakeLTRB(row.left() + 8.0F, row.top() + 4.0F,
                                         row.right() - 8.0F - rules_scroll_.ScrollbarInset(10.0F),
                                         row.bottom() - 4.0F));
            rule_row_rects_.push_back(row);
            rule_row_names_.push_back(rules_[i].name);
        }
        DrawScrollbar(canvas, rules_list_rect_, rules_scroll_, mouse_x_, mouse_y_, palette);
        canvas->restore();

        const float half_w = (left_w - 8.0F) * 0.5F;
        new_rule_btn_ = SkRect::MakeXYWH(pad, rules_list_rect_.bottom() + 8.0F, half_w, btn_row_h);
        delete_rule_btn_ = SkRect::MakeXYWH(new_rule_btn_.right() + 8.0F,
                                            rules_list_rect_.bottom() + 8.0F, half_w, btn_row_h);
        DrawToolbarButton(canvas, new_rule_btn_, "New Rule", fonts.body, palette,
                          new_rule_btn_.contains(mouse_x_, mouse_y_), false, true, false);
        DrawToolbarButton(canvas, delete_rule_btn_, "Delete", fonts.body, palette,
                          delete_rule_btn_.contains(mouse_x_, mouse_y_), false,
                          !selected_rule_name_.empty(), false, true);

        const float right_x = pad + left_w + 12.0F;
        const float right_w = win_w - pad - right_x;
        const SkRect group_rect = SkRect::MakeXYWH(right_x, body_top, right_w, body_h);
        DrawGroupBox(canvas, group_rect, "Rule Configuration", fonts.body, palette);

        const float gx = group_rect.left() + 14.0F;
        const float lw = 122.0F;
        const float ix = gx + lw + 8.0F;
        const float iw = group_rect.right() - 14.0F - ix;
        float y = group_rect.top() + 28.0F;

        auto draw_labeled_input = [&](std::string_view lbl, TextInputState& inp, SkRect& out_r) {
            DrawTextBox(canvas, lbl, fonts.body, palette.text_secondary,
                        SkRect::MakeXYWH(gx, y, lw, 26.0F));
            out_r = SkRect::MakeXYWH(ix, y, iw, 26.0F);
            DrawSearchInput(canvas, out_r, inp, fonts.body, palette, cursor_visible, false, true,
                            false);
            y += 32.0F;
        };

        draw_labeled_input("Rule Name:", rule_name_input_, rule_name_rect_);
        draw_labeled_input("Must Contain:", must_contain_input_, must_contain_rect_);
        draw_labeled_input("Must Not Contain:", must_not_contain_input_, must_not_contain_rect_);

        const float cb_w = (group_rect.width() - 28.0F) * 0.5F;
        rule_enabled_rect_ = SkRect::MakeXYWH(gx, y, cb_w, 24.0F);
        rule_regex_rect_ = SkRect::MakeXYWH(gx + cb_w, y, cb_w, 24.0F);
        DrawCheckbox(canvas, rule_enabled_rect_, rule_enabled_, "Enabled", fonts.body, palette);
        DrawCheckbox(canvas, rule_regex_rect_, rule_use_regex_, "Use Regex", fonts.body, palette);
        y += 28.0F;

        rule_smart_rect_ = SkRect::MakeXYWH(gx, y, cb_w, 24.0F);
        rule_paused_rect_ = SkRect::MakeXYWH(gx + cb_w, y, cb_w, 24.0F);
        DrawCheckbox(canvas, rule_smart_rect_, rule_smart_episode_, "Smart Episode Filter",
                     fonts.body, palette);
        DrawCheckbox(canvas, rule_paused_rect_, rule_add_paused_, "Add Paused", fonts.body,
                     palette);
        y += 32.0F;

        DrawTextBox(canvas, "Apply To Feed:", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(gx, y, lw, 26.0F));
        rule_feed_rect_ = SkRect::MakeXYWH(ix, y, iw, 26.0F);
        const std::string_view feed_label =
            rule_feed_dropdown_.selected_index < rule_feed_dropdown_.options.size()
                ? std::string_view(rule_feed_dropdown_.options[rule_feed_dropdown_.selected_index])
                : std::string_view("All Feeds");
        DrawDropdownTrigger(canvas, rule_feed_rect_, feed_label, fonts.body, palette,
                            rule_feed_rect_.contains(mouse_x_, mouse_y_), rule_feed_dropdown_.open);
        y += 32.0F;

        draw_labeled_input("Category:", category_input_, category_rect_);

        DrawTextBox(canvas, "Save Path:", fonts.body, palette.text_secondary,
                    SkRect::MakeXYWH(gx, y, lw, 26.0F));
        const float browse_w = 78.0F;
        browse_path_btn_ =
            SkRect::MakeXYWH(group_rect.right() - 14.0F - browse_w, y, browse_w, 26.0F);
        save_path_rect_ =
            SkRect::MakeXYWH(ix, y, std::max(80.0F, browse_path_btn_.left() - 6.0F - ix), 26.0F);
        DrawSearchInput(canvas, save_path_rect_, save_path_input_, fonts.body, palette,
                        cursor_visible, false, true, false);
        DrawToolbarButton(canvas, browse_path_btn_, "Browse", fonts.body, palette,
                          browse_path_btn_.contains(mouse_x_, mouse_y_), false, true, false);
        y += 34.0F;

        RssRule draft;
        draft.enabled = true;
        if (rule_feed_dropdown_.selected_index > 0U &&
            rule_feed_dropdown_.selected_index - 1U < feeds_.size()) {
            draft.feed_url = feeds_[rule_feed_dropdown_.selected_index - 1U].url;
        }
        draft.must_contain = must_contain_input_.text;
        draft.must_not_contain = must_not_contain_input_.text;
        draft.use_regex = rule_use_regex_;
        draft.smart_episode_filter = rule_smart_episode_;
        const auto preview = EvaluateRssRulePreview(draft, feeds_);

        save_rule_btn_ = SkRect::MakeXYWH(group_rect.right() - 14.0F - 110.0F,
                                          group_rect.bottom() - 36.0F, 110.0F, 28.0F);

        const std::string preview_hdr =
            !preview.regex_error.empty()
                ? ("Regex error: " + preview.regex_error)
                : ("Matching Articles (" + std::to_string(preview.matches.size()) + " of " +
                   std::to_string(preview.total_evaluated) + ")");
        DrawTextBox(canvas, preview_hdr, fonts.small,
                    preview.regex_error.empty() ? palette.text_secondary : palette.status_error,
                    SkRect::MakeLTRB(gx, y, group_rect.right() - 14.0F, y + 18.0F), TextAlign::Left,
                    true);
        y += 20.0F;

        const float preview_bottom = save_rule_btn_.top() - 8.0F;
        if (preview_bottom > y + 28.0F) {
            preview_list_rect_ =
                SkRect::MakeLTRB(gx, y, group_rect.right() - 14.0F, preview_bottom);
            DrawInsetListFrame(canvas, preview_list_rect_, palette);
            constexpr float kPreviewRowH = 20.0F;
            preview_scroll_.SetBounds(static_cast<float>(preview.matches.size()) * kPreviewRowH,
                                      std::max(1.0F, preview_list_rect_.height() - 4.0F));
            canvas->save();
            canvas->clipRect(preview_list_rect_.makeInset(2.0F, 2.0F));
            if (!preview.regex_error.empty()) {
                DrawTextBox(canvas, "Fix regular expression syntax to preview matches.",
                            fonts.small, palette.status_error, preview_list_rect_,
                            TextAlign::Center, true);
            } else if (preview.matches.empty()) {
                DrawTextBox(canvas,
                            preview.total_evaluated == 0U
                                ? "Refresh RSS feeds to preview matching articles."
                                : "No loaded articles match this rule.",
                            fonts.small, palette.text_muted, preview_list_rect_, TextAlign::Center,
                            true);
            } else {
                const float pw = std::max(40.0F, preview_list_rect_.width() - 12.0F -
                                                     preview_scroll_.ScrollbarInset(10.0F));
                for (std::size_t i = 0U; i < preview.matches.size(); ++i) {
                    const float ry = preview_list_rect_.top() + 2.0F +
                                     static_cast<float>(i) * kPreviewRowH -
                                     preview_scroll_.offset_y;
                    if (ry + kPreviewRowH < preview_list_rect_.top() ||
                        ry > preview_list_rect_.bottom()) {
                        continue;
                    }
                    const auto& m = preview.matches[i];
                    const std::string line =
                        m.feed_name.empty() ? m.title : ("[" + m.feed_name + "] " + m.title);
                    DrawTextBox(
                        canvas, line, fonts.small,
                        m.downloaded ? palette.accent_primary : palette.text_primary,
                        SkRect::MakeXYWH(preview_list_rect_.left() + 6.0F, ry, pw, kPreviewRowH),
                        TextAlign::Left, true);
                }
            }
            DrawScrollbar(canvas, preview_list_rect_, preview_scroll_, mouse_x_, mouse_y_, palette);
            canvas->restore();
        } else {
            preview_list_rect_ = SkRect::MakeEmpty();
        }

        DrawToolbarButton(canvas, save_rule_btn_, "Save Rule", fonts.body, palette,
                          save_rule_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    }

    const float close_w = 88.0F;
    const float close_y = footer_top + ((DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F);
    close_btn_ = SkRect::MakeXYWH(win_w - pad - close_w, close_y, close_w, DialogMetrics::kButtonH);
    DrawClassicDialogFooter(canvas, win_w, win_h, palette, status_error_, &fonts.small,
                            close_btn_.left() - 12.0F);
    DrawToolbarButton(canvas, close_btn_, "Close", fonts.body, palette,
                      close_btn_.contains(mouse_x_, mouse_y_), false, true, false);

    if (active_tab_ == 1 && rule_feed_dropdown_.open) {
        DrawDropdownPopup(canvas, rule_feed_dropdown_, mouse_x_, mouse_y_, fonts.body, palette);
    }
}

bool RssDialog::OnMouseMove(float x, float y) {
    mouse_x_ = x;
    mouse_y_ = y;
    for (const auto& [inp, r] : std::array<std::pair<TextInputState*, SkRect>, 7>{
             {{&feed_url_input_, feed_url_rect_},
              {&feed_interval_input_, feed_interval_rect_},
              {&rule_name_input_, rule_name_rect_},
              {&must_contain_input_, must_contain_rect_},
              {&must_not_contain_input_, must_not_contain_rect_},
              {&category_input_, category_rect_},
              {&save_path_input_, save_path_rect_}}}) {
        if (inp->mouse_selecting && HandleTextInputMouseMove(*inp, r, input_font_, x)) {
            return true;
        }
    }
    auto to_ui = [](SkRect r) { return UiRect{r.left(), r.top(), r.width(), r.height()}; };
    if (feeds_scroll_.scrollbar_dragging) {
        feeds_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(to_ui(feeds_list_rect_)),
                                          y);
        return true;
    }
    if (articles_scroll_.scrollbar_dragging) {
        articles_scroll_.UpdateScrollbarDrag(
            ScrollState::ScrollbarTrackRect(to_ui(articles_list_rect_)), y);
        return true;
    }
    if (rules_scroll_.scrollbar_dragging) {
        rules_scroll_.UpdateScrollbarDrag(ScrollState::ScrollbarTrackRect(to_ui(rules_list_rect_)),
                                          y);
        return true;
    }
    if (preview_scroll_.scrollbar_dragging) {
        preview_scroll_.UpdateScrollbarDrag(
            ScrollState::ScrollbarTrackRect(to_ui(preview_list_rect_)), y);
        return true;
    }
    hovered_tab_.reset();
    for (std::size_t i = 0; i < tab_rects_.size(); ++i) {
        if (tab_rects_[i].contains(x, y)) {
            hovered_tab_ = i;
            break;
        }
    }
    return open_;
}

void RssDialog::OnMouseUp() noexcept {
    feeds_scroll_.EndScrollbarDrag();
    articles_scroll_.EndScrollbarDrag();
    rules_scroll_.EndScrollbarDrag();
    preview_scroll_.EndScrollbarDrag();
    for (TextInputState* inp : std::array<TextInputState*, 8>{
             &feed_url_input_, &feed_interval_input_, &article_filter_input_, &rule_name_input_,
             &must_contain_input_, &must_not_contain_input_, &category_input_, &save_path_input_}) {
        inp->mouse_selecting = false;
    }
}

bool RssDialog::OnMouseWheel(float delta_y) {
    if (!open_) {
        return false;
    }
    if (active_tab_ == 0) {
        if (feeds_list_rect_.contains(mouse_x_, mouse_y_)) {
            feeds_scroll_.ScrollBy(-delta_y * 36.0F);
            return true;
        }
        if (articles_list_rect_.contains(mouse_x_, mouse_y_)) {
            articles_scroll_.ScrollBy(-delta_y * 36.0F);
            return true;
        }
    } else if (rules_list_rect_.contains(mouse_x_, mouse_y_)) {
        rules_scroll_.ScrollBy(-delta_y * 36.0F);
        return true;
    } else if (preview_list_rect_.contains(mouse_x_, mouse_y_)) {
        preview_scroll_.ScrollBy(-delta_y * 36.0F);
        return true;
    }
    return false;
}

bool RssDialog::OnMouseDown(float x, float y, const FolderPicker& pick_folder) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (rule_feed_dropdown_.open) {
        if (const auto idx = rule_feed_dropdown_.HitTestItem(x, y)) {
            rule_feed_dropdown_.selected_index = *idx;
            rule_feed_dropdown_.Close();
            return true;
        }
        rule_feed_dropdown_.Close();
        return true;
    }

    if (close_btn_.contains(x, y)) {
        Close();
        return true;
    }

    for (std::size_t i = 0; i < tab_rects_.size(); ++i) {
        if (tab_rects_[i].contains(x, y)) {
            if (i != active_tab_) {
                active_tab_ = i;
                BlurAllInputs();
                status_error_.clear();
            }
            return true;
        }
    }

    BlurAllInputs();

    if (active_tab_ == 0) {
        if (HandleTextInputMouseDown(feed_url_input_, feed_url_rect_, input_font_, x, y)) {
            return true;
        }
        if (HandleTextInputMouseDown(feed_interval_input_, feed_interval_rect_, input_font_, x,
                                     y)) {
            return true;
        }
        if (HandleTextInputMouseDown(article_filter_input_, article_filter_rect_, input_font_, x,
                                     y)) {
            return true;
        }
        if (add_feed_btn_.contains(x, y)) {
            SubmitAddFeed();
            return true;
        }
        if (refresh_all_btn_.contains(x, y) && !feeds_.empty()) {
            RssDialogAction act;
            act.type = RssDialogAction::Type::RefreshAll;
            pending_actions_.push_back(std::move(act));
            return true;
        }
        if (refresh_feed_btn_.contains(x, y) && !selected_feed_url_.empty()) {
            RssDialogAction act;
            act.type = RssDialogAction::Type::RefreshFeed;
            act.feed_url = selected_feed_url_;
            pending_actions_.push_back(std::move(act));
            return true;
        }
        if (remove_feed_btn_.contains(x, y) && !selected_feed_url_.empty()) {
            RssDialogAction act;
            act.type = RssDialogAction::Type::RemoveFeed;
            act.feed_url = selected_feed_url_;
            pending_actions_.push_back(std::move(act));
            selected_feed_url_.clear();
            selected_article_guid_.clear();
            return true;
        }
        if (download_article_btn_.contains(x, y)) {
            QueueDownloadSelectedArticle();
            return true;
        }
        if (open_article_btn_.contains(x, y)) {
            QueueOpenSelectedArticle();
            return true;
        }
        if (copy_article_btn_.contains(x, y)) {
            QueueCopySelectedArticleUrl();
            return true;
        }
        if (toggle_read_btn_.contains(x, y)) {
            QueueToggleSelectedArticleDownloaded();
            return true;
        }
        if (create_rule_btn_.contains(x, y)) {
            StartRuleFromSelectedArticle();
            return true;
        }
        auto to_ui = [](SkRect r) { return UiRect{r.left(), r.top(), r.width(), r.height()}; };
        if (feeds_scroll_.BeginScrollbarDrag(
                ScrollState::ScrollbarTrackRect(to_ui(feeds_list_rect_)), x, y) ||
            articles_scroll_.BeginScrollbarDrag(
                ScrollState::ScrollbarTrackRect(to_ui(articles_list_rect_)), x, y)) {
            return true;
        }
        for (std::size_t i = 0; i < feed_row_rects_.size(); ++i) {
            if (feed_row_rects_[i].contains(x, y)) {
                selected_feed_url_ = feed_row_urls_[i];
                selected_article_guid_.clear();
                articles_scroll_.offset_y = 0.0F;
                return true;
            }
        }
        for (std::size_t i = 0; i < article_row_rects_.size(); ++i) {
            if (article_row_rects_[i].contains(x, y)) {
                const auto now = std::chrono::steady_clock::now();
                const bool is_double =
                    !selected_feed_url_.empty() &&
                    last_article_click_guid_ == article_row_guids_[i] &&
                    (now - last_article_click_time_) <= std::chrono::milliseconds(500);
                selected_article_guid_ = article_row_guids_[i];
                last_article_click_guid_ = selected_article_guid_;
                last_article_click_time_ = now;
                if (is_double) {
                    if (const auto* art = SelectedArticle();
                        art != nullptr && !art->torrent_url.empty()) {
                        if (IsDownloadableArticle(*art)) {
                            QueueDownloadSelectedArticle();
                        } else {
                            QueueOpenSelectedArticle();
                        }
                    }
                }
                return true;
            }
        }
        return true;
    }

    if (new_rule_btn_.contains(x, y)) {
        ClearRuleEditor();
        rule_name_input_.Focus();
        status_error_.clear();
        return true;
    }
    if (delete_rule_btn_.contains(x, y) && !selected_rule_name_.empty()) {
        RssDialogAction act;
        act.type = RssDialogAction::Type::RemoveRule;
        act.rule_name = selected_rule_name_;
        pending_actions_.push_back(std::move(act));
        ClearRuleEditor();
        return true;
    }
    if (rules_scroll_.BeginScrollbarDrag(ScrollState::ScrollbarTrackRect(UiRect{
                                             rules_list_rect_.left(), rules_list_rect_.top(),
                                             rules_list_rect_.width(), rules_list_rect_.height()}),
                                         x, y)) {
        return true;
    }
    if (preview_scroll_.BeginScrollbarDrag(
            ScrollState::ScrollbarTrackRect(
                UiRect{preview_list_rect_.left(), preview_list_rect_.top(),
                       preview_list_rect_.width(), preview_list_rect_.height()}),
            x, y)) {
        return true;
    }
    for (std::size_t i = 0; i < rule_row_rects_.size(); ++i) {
        if (rule_row_rects_[i].contains(x, y)) {
            for (const auto& r : rules_) {
                if (r.name == rule_row_names_[i]) {
                    LoadRuleIntoEditor(r);
                    status_error_.clear();
                    break;
                }
            }
            return true;
        }
    }

    if (HandleTextInputMouseDown(rule_name_input_, rule_name_rect_, input_font_, x, y)) {
    } else if (HandleTextInputMouseDown(must_contain_input_, must_contain_rect_, input_font_, x,
                                        y)) {
    } else if (HandleTextInputMouseDown(must_not_contain_input_, must_not_contain_rect_,
                                        input_font_, x, y)) {
    } else if (HandleTextInputMouseDown(category_input_, category_rect_, input_font_, x, y)) {
    } else if (HandleTextInputMouseDown(save_path_input_, save_path_rect_, input_font_, x, y)) {
    } else if (rule_enabled_rect_.contains(x, y)) {
        rule_enabled_ = !rule_enabled_;
    } else if (rule_regex_rect_.contains(x, y)) {
        rule_use_regex_ = !rule_use_regex_;
    } else if (rule_smart_rect_.contains(x, y)) {
        rule_smart_episode_ = !rule_smart_episode_;
    } else if (rule_paused_rect_.contains(x, y)) {
        rule_add_paused_ = !rule_add_paused_;
    } else if (rule_feed_rect_.contains(x, y)) {
        LayoutDropdownPopup(rule_feed_dropdown_,
                            UiRect{rule_feed_rect_.left(), rule_feed_rect_.top(),
                                   rule_feed_rect_.width(), rule_feed_rect_.height()},
                            win_w_, win_h_, 26.0F);
    } else if (browse_path_btn_.contains(x, y)) {
        if (pick_folder) {
            if (auto dir = pick_folder()) {
                save_path_input_.SetText(dir->string());
            }
        }
    } else if (save_rule_btn_.contains(x, y)) {
        SubmitSaveRule();
    }
    return true;
}

void RssDialog::SubmitAddFeed() {
    if (feed_url_input_.text.empty()) {
        status_error_ = "Enter a feed URL.";
        return;
    }
    std::uint32_t mins = 15;
    if (!feed_interval_input_.text.empty()) {
        std::uint32_t parsed = 0;
        const auto* begin = feed_interval_input_.text.data();
        const auto* end = begin + feed_interval_input_.text.size();
        if (auto [ptr, ec] = std::from_chars(begin, end, parsed);
            ec == std::errc() && ptr == end && parsed > 0) {
            mins = parsed;
        }
    }
    RssDialogAction act;
    act.type = RssDialogAction::Type::AddFeed;
    act.feed_url = feed_url_input_.text;
    act.refresh_minutes = mins;
    pending_actions_.push_back(std::move(act));
    selected_feed_url_ = feed_url_input_.text;
    feed_url_input_.SetText("");
    status_error_.clear();
}

void RssDialog::SubmitSaveRule() {
    if (rule_name_input_.text.empty()) {
        status_error_ = "Enter a rule name.";
        return;
    }
    RssRule rule;
    rule.name = rule_name_input_.text;
    rule.enabled = rule_enabled_;
    rule.must_contain = must_contain_input_.text;
    rule.must_not_contain = must_not_contain_input_.text;
    rule.use_regex = rule_use_regex_;
    rule.smart_episode_filter = rule_smart_episode_;
    rule.category = category_input_.text;
    rule.save_path = save_path_input_.text;
    rule.add_paused = rule_add_paused_;
    if (rule_feed_dropdown_.selected_index > 0 &&
        rule_feed_dropdown_.selected_index - 1 < feeds_.size()) {
        rule.feed_url = feeds_[rule_feed_dropdown_.selected_index - 1].url;
    }
    for (const auto& existing : rules_) {
        if (existing.name == rule.name) {
            rule.downloaded_episodes = existing.downloaded_episodes;
            break;
        }
    }
    selected_rule_name_ = rule.name;
    RssDialogAction act;
    act.type = RssDialogAction::Type::UpsertRule;
    act.rule = std::move(rule);
    pending_actions_.push_back(std::move(act));
    status_error_.clear();
}

bool RssDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift, const ClipboardGetter& get_clip,
                          const ClipboardSetter& set_clip) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (rule_feed_dropdown_.open) {
            rule_feed_dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (vk == VK_TAB) {
        if (active_tab_ == 0) {
            std::array<TextInputState*, 3> tab0{&feed_url_input_, &feed_interval_input_,
                                                &article_filter_input_};
            return CycleTextInputFocus(tab0, shift);
        }
        std::array<TextInputState*, 5> tab1{&rule_name_input_, &must_contain_input_,
                                            &must_not_contain_input_, &category_input_,
                                            &save_path_input_};
        return CycleTextInputFocus(tab1, shift);
    }
    if (vk == VK_RETURN) {
        if (active_tab_ == 0 && (feed_url_input_.focused || feed_interval_input_.focused)) {
            SubmitAddFeed();
            return true;
        }
        if (active_tab_ == 1 && (rule_name_input_.focused || must_contain_input_.focused ||
                                 must_not_contain_input_.focused || category_input_.focused ||
                                 save_path_input_.focused)) {
            SubmitSaveRule();
            return true;
        }
    }
    const TextInputKeyCallbacks clip_cb{get_clip, set_clip};
    for (TextInputState* inp : std::array<TextInputState*, 8>{
             &feed_url_input_, &feed_interval_input_, &article_filter_input_, &rule_name_input_,
             &must_contain_input_, &must_not_contain_input_, &category_input_, &save_path_input_}) {
        if (inp->focused && HandleTextInputKey(*inp, vk, ctrl, shift, clip_cb)) {
            if (inp == &article_filter_input_) {
                articles_scroll_.offset_y = 0.0F;
            }
            return true;
        }
    }
    return false;
}

bool RssDialog::OnChar(std::uint32_t codepoint) {
    if (!open_ || codepoint < 32 || codepoint == 127) {
        return false;
    }
    if (feed_url_input_.focused) {
        feed_url_input_.InsertChar(codepoint);
        return true;
    }
    if (feed_interval_input_.focused) {
        if (codepoint >= '0' && codepoint <= '9') {
            feed_interval_input_.InsertChar(codepoint);
            return true;
        }
        return false;
    }
    if (article_filter_input_.focused) {
        article_filter_input_.InsertChar(codepoint);
        articles_scroll_.offset_y = 0.0F;
        return true;
    }
    if (rule_name_input_.focused) {
        rule_name_input_.InsertChar(codepoint);
        return true;
    }
    if (must_contain_input_.focused) {
        must_contain_input_.InsertChar(codepoint);
        return true;
    }
    if (must_not_contain_input_.focused) {
        must_not_contain_input_.InsertChar(codepoint);
        return true;
    }
    if (category_input_.focused) {
        category_input_.InsertChar(codepoint);
        return true;
    }
    if (save_path_input_.focused) {
        save_path_input_.InsertChar(codepoint);
        return true;
    }
    return false;
}

CursorShape RssDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (rule_feed_dropdown_.open) {
        return (rule_feed_dropdown_.HitTestItem(x, y).has_value() ||
                rule_feed_dropdown_.trigger_rect.Contains(x, y))
                   ? CursorShape::Hand
                   : CursorShape::Arrow;
    }
    if (active_tab_ == 0) {
        if (feed_url_rect_.contains(x, y) || feed_interval_rect_.contains(x, y) ||
            article_filter_rect_.contains(x, y)) {
            return CursorShape::IBeam;
        }
        if (add_feed_btn_.contains(x, y) || (!feeds_.empty() && refresh_all_btn_.contains(x, y)) ||
            (!selected_feed_url_.empty() &&
             (refresh_feed_btn_.contains(x, y) || remove_feed_btn_.contains(x, y))) ||
            (!selected_article_guid_.empty() &&
             (download_article_btn_.contains(x, y) || open_article_btn_.contains(x, y) ||
              copy_article_btn_.contains(x, y) || toggle_read_btn_.contains(x, y) ||
              create_rule_btn_.contains(x, y))) ||
            (!feed_row_rects_.empty() && feeds_list_rect_.contains(x, y)) ||
            (!article_row_rects_.empty() && articles_list_rect_.contains(x, y))) {
            return CursorShape::Hand;
        }
    } else {
        if (rule_name_rect_.contains(x, y) || must_contain_rect_.contains(x, y) ||
            must_not_contain_rect_.contains(x, y) || category_rect_.contains(x, y) ||
            save_path_rect_.contains(x, y)) {
            return CursorShape::IBeam;
        }
        if (new_rule_btn_.contains(x, y) ||
            (!selected_rule_name_.empty() && delete_rule_btn_.contains(x, y)) ||
            (!rule_row_rects_.empty() && rules_list_rect_.contains(x, y)) ||
            rule_enabled_rect_.contains(x, y) || rule_regex_rect_.contains(x, y) ||
            rule_smart_rect_.contains(x, y) || rule_paused_rect_.contains(x, y) ||
            rule_feed_rect_.contains(x, y) || browse_path_btn_.contains(x, y) ||
            save_rule_btn_.contains(x, y)) {
            return CursorShape::Hand;
        }
    }
    if (close_btn_.contains(x, y) || tab_rects_[0].contains(x, y) || tab_rects_[1].contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

std::vector<RssDialogAction> RssDialog::TakeActions() {
    auto out = std::move(pending_actions_);
    pending_actions_.clear();
    return out;
}

bool RssDialog::OnRightClick(float x, float y) {
    if (!open_ || active_tab_ != 0) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    for (std::size_t i = 0; i < article_row_rects_.size(); ++i) {
        if (article_row_rects_[i].contains(x, y)) {
            selected_article_guid_ = article_row_guids_[i];
            return true;
        }
    }
    return false;
}

} // namespace harbour
