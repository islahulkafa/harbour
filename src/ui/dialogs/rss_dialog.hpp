#pragma once

#include "session/rss_engine.hpp"
#include "session/snapshot.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkRect.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace harbour {

struct RssDialogAction {
    enum class Type {
        AddFeed,
        RemoveFeed,
        RefreshFeed,
        RefreshAll,
        DownloadArticle,
        OpenUrl,
        CopyText,
        SetArticleDownloaded,
        UpsertRule,
        RemoveRule,
    };

    Type type{Type::RefreshAll};
    std::string feed_url;
    std::string guid;
    std::string text;
    bool downloaded{false};
    std::uint32_t refresh_minutes{15};
    RssRule rule;
    std::string rule_name;
};

class RssDialog {
public:
    using FolderPicker = std::function<std::optional<std::filesystem::path>()>;
    using ClipboardGetter = std::function<std::string()>;
    using ClipboardSetter = std::function<void(std::string_view)>;

    void Open(const SessionSnapshot* snap = nullptr);
    void Close() noexcept {
        open_ = false;
        rule_feed_dropdown_.Close();
    }
    [[nodiscard]] bool IsOpen() const noexcept { return open_; }

    void Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
              const ThemePalette& palette, bool cursor_visible, const SessionSnapshot* snap);

    bool OnMouseMove(float x, float y);
    bool OnMouseDown(float x, float y, const FolderPicker& pick_folder = {});
    bool OnRightClick(float x, float y);
    void OnMouseUp() noexcept;
    bool OnMouseWheel(float delta_y);
    bool OnKeyDown(std::uint32_t vk, bool ctrl, bool shift, const ClipboardGetter& get_clip,
                   const ClipboardSetter& set_clip = {});
    bool OnChar(std::uint32_t codepoint);
    [[nodiscard]] CursorShape CursorForPoint(float x, float y) const noexcept;
    [[nodiscard]] std::vector<RssDialogAction> TakeActions();
    [[nodiscard]] const RssArticle* SelectedArticle() const noexcept;
    [[nodiscard]] static bool IsDownloadableArticle(const RssArticle& art) noexcept;
    [[nodiscard]] const std::string& SelectedFeedUrl() const noexcept { return selected_feed_url_; }
    void QueueOpenSelectedArticle();
    void QueueCopySelectedArticleUrl();
    void QueueDownloadSelectedArticle();
    void QueueToggleSelectedArticleDownloaded();
    void StartRuleFromSelectedArticle();

private:
    void BlurAllInputs() noexcept;
    void LoadRuleIntoEditor(const RssRule& rule);
    void ClearRuleEditor();
    void SyncFromSnapshot(const SessionSnapshot* snap);
    [[nodiscard]] bool AnyInputFocused() const noexcept;
    void SubmitAddFeed();
    void SubmitSaveRule();

    bool open_{false};
    std::size_t active_tab_{0};
    std::optional<std::size_t> hovered_tab_;
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    float win_w_{780.0F};
    float win_h_{500.0F};
    SkFont input_font_{};

    std::vector<RssFeedSnapshot> feeds_;
    std::vector<RssRule> rules_;
    std::vector<RssDialogAction> pending_actions_;

    std::string selected_feed_url_;
    std::string selected_article_guid_;
    std::string selected_rule_name_;
    std::string status_error_;
    std::uint64_t last_seen_error_seq_{0};
    std::string last_error_feed_url_;
    std::string temp_url_error_;
    std::chrono::steady_clock::time_point temp_url_error_until_{};
    std::string last_article_click_guid_;
    std::chrono::steady_clock::time_point last_article_click_time_{};

    TextInputState feed_url_input_;
    TextInputState feed_interval_input_;
    TextInputState article_filter_input_;
    ScrollState feeds_scroll_;
    ScrollState articles_scroll_;
    ScrollState rules_scroll_;
    ScrollState preview_scroll_;

    TextInputState rule_name_input_;
    TextInputState must_contain_input_;
    TextInputState must_not_contain_input_;
    TextInputState category_input_;
    TextInputState save_path_input_;
    bool rule_enabled_{true};
    bool rule_use_regex_{false};
    bool rule_smart_episode_{false};
    bool rule_add_paused_{false};
    DropdownState rule_feed_dropdown_;

    std::array<SkRect, 2> tab_rects_{};
    SkRect close_btn_{};
    SkRect feed_url_rect_{};
    SkRect feed_interval_rect_{};
    SkRect add_feed_btn_{};
    SkRect refresh_all_btn_{};
    SkRect feeds_list_rect_{};
    SkRect refresh_feed_btn_{};
    SkRect remove_feed_btn_{};
    SkRect article_filter_rect_{};
    SkRect articles_list_rect_{};
    SkRect download_article_btn_{};
    SkRect open_article_btn_{};
    SkRect copy_article_btn_{};
    SkRect toggle_read_btn_{};
    SkRect create_rule_btn_{};

    SkRect rules_list_rect_{};
    SkRect new_rule_btn_{};
    SkRect delete_rule_btn_{};
    SkRect rule_name_rect_{};
    SkRect must_contain_rect_{};
    SkRect must_not_contain_rect_{};
    SkRect rule_enabled_rect_{};
    SkRect rule_regex_rect_{};
    SkRect rule_smart_rect_{};
    SkRect rule_paused_rect_{};
    SkRect rule_feed_rect_{};
    SkRect category_rect_{};
    SkRect save_path_rect_{};
    SkRect browse_path_btn_{};
    SkRect save_rule_btn_{};
    SkRect preview_list_rect_{};

    std::vector<SkRect> feed_row_rects_;
    std::vector<std::string> feed_row_urls_;
    std::vector<SkRect> article_row_rects_;
    std::vector<std::string> article_row_guids_;
    std::vector<SkRect> rule_row_rects_;
    std::vector<std::string> rule_row_names_;
};

} // namespace harbour
