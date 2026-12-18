#include "ui/dialogs/update_dialog.hpp"

#include "core/version.hpp"
#include "platform/network_interface.hpp"
#include "tracker/http_client.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <chrono>
#include <format>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

struct WrappedSegment {
    std::string text;
    MarkdownSpanStyle style{MarkdownSpanStyle::Normal};
    float width{0.0F};
};

struct WrappedLine {
    std::vector<WrappedSegment> segments;
    float height{18.0F};
    float indent{0.0F};
    bool is_bullet_first{false};
    bool is_heading{false};
    bool draw_divider{false};
    float top_pad{0.0F};
    MarkdownBlockKind kind{MarkdownBlockKind::Paragraph};
};

[[nodiscard]] float MeasureSegmentWidth(const SkFont& base_font, const SkFont& bold_font,
                                        const SkFont& code_font, std::string_view text,
                                        MarkdownSpanStyle style) {
    if (style == MarkdownSpanStyle::Code) {
        return code_font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8) + 8.0F;
    }
    const SkFont& f = (style == MarkdownSpanStyle::Bold) ? bold_font : base_font;
    return f.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
}

[[nodiscard]] SkFont MakeCrispHeadingFont(const DialogFonts& fonts, float size) {
    SkFont f = fonts.header;
    f.setSize(size);
    return f;
}

[[nodiscard]] std::vector<WrappedLine> LayoutMarkdownBlocks(std::span<const MarkdownBlock> blocks,
                                                            float max_width,
                                                            const DialogFonts& fonts) {
    const SkFont h12_font = MakeCrispHeadingFont(fonts, 14.5F);
    const SkFont h3_font = MakeCrispHeadingFont(fonts, 13.0F);
    const SkFont bold_small = MakeCrispHeadingFont(fonts, fonts.small.getSize());

    std::vector<WrappedLine> out;
    for (const auto& block : blocks) {
        if (block.kind == MarkdownBlockKind::Blank) {
            WrappedLine blank;
            blank.height = 8.0F;
            blank.kind = MarkdownBlockKind::Blank;
            out.push_back(std::move(blank));
            continue;
        }
        const bool is_h12 =
            block.kind == MarkdownBlockKind::Heading1 || block.kind == MarkdownBlockKind::Heading2;
        const bool is_h3 = block.kind == MarkdownBlockKind::Heading3;
        const bool is_bullet = block.kind == MarkdownBlockKind::Bullet;
        const float indent = is_bullet ? 14.0F : 0.0F;
        const float avail_w = std::max(60.0F, max_width - indent);
        const SkFont& base_font = is_h12 ? h12_font : (is_h3 ? h3_font : fonts.small);
        const SkFont& bold_font = is_h12 ? h12_font : (is_h3 ? h3_font : bold_small);
        const float line_h = is_h12 ? 23.0F : (is_h3 ? 20.0F : 18.0F);

        WrappedLine cur;
        cur.height = line_h;
        cur.indent = indent;
        cur.is_bullet_first = is_bullet;
        cur.is_heading = is_h12 || is_h3;
        cur.top_pad = (!out.empty() && (is_h12 || is_h3)) ? 6.0F : 0.0F;
        cur.kind = block.kind;
        float cur_w = 0.0F;

        auto push_line = [&]() {
            if (!cur.segments.empty()) {
                out.push_back(std::move(cur));
                cur = WrappedLine{};
                cur.height = line_h;
                cur.indent = indent;
                cur.is_heading = is_h12 || is_h3;
                cur.kind = block.kind;
                cur_w = 0.0F;
            }
        };

        for (const auto& span : block.spans) {
            if (span.style == MarkdownSpanStyle::Code) {
                const float w = MeasureSegmentWidth(base_font, bold_font, fonts.small, span.text,
                                                    MarkdownSpanStyle::Code);
                if (cur_w > 0.0F && cur_w + w > avail_w) {
                    push_line();
                }
                cur.segments.push_back(WrappedSegment{span.text, MarkdownSpanStyle::Code, w});
                cur_w += w;
                continue;
            }

            std::size_t pos = 0U;
            while (pos < span.text.size()) {
                std::size_t next = span.text.find(' ', pos);
                if (next == std::string::npos) {
                    next = span.text.size();
                } else {
                    ++next;
                }
                std::string token = span.text.substr(pos, next - pos);
                pos = next;
                if (cur_w == 0.0F) {
                    while (!token.empty() && token.front() == ' ') {
                        token.erase(token.begin());
                    }
                    if (token.empty()) {
                        continue;
                    }
                }
                const float w =
                    MeasureSegmentWidth(base_font, bold_font, fonts.small, token, span.style);
                if (cur_w > 0.0F && cur_w + w > avail_w) {
                    push_line();
                    while (!token.empty() && token.front() == ' ') {
                        token.erase(token.begin());
                    }
                    if (token.empty()) {
                        continue;
                    }
                }
                const float tw =
                    MeasureSegmentWidth(base_font, bold_font, fonts.small, token, span.style);
                if (!cur.segments.empty() && cur.segments.back().style == span.style) {
                    cur.segments.back().text += token;
                    cur.segments.back().width += tw;
                } else {
                    cur.segments.push_back(WrappedSegment{std::move(token), span.style, tw});
                }
                cur_w += tw;
            }
        }
        push_line();
        if (is_h12 && !out.empty()) {
            out.back().draw_divider = true;
            out.back().height += 6.0F;
        }
    }
    return out;
}

} // namespace

UpdateDialog::~UpdateDialog() { CancelWorker(); }

void UpdateDialog::SetWakeCallback(std::function<void()> cb) { wake_cb_ = std::move(cb); }

void UpdateDialog::Open(const SessionSettings& settings,
                        std::optional<GitHubReleaseInfo> preloaded) {
    CancelWorker();
    settings_ = settings;
    notes_scroll_ = {};
    open_.store(true);

    if (preloaded.has_value()) {
        std::scoped_lock lock(state_mutex_);
        release_ = std::move(preloaded);
        error_text_.clear();
        note_blocks_ = ParseReleaseNotesMarkdown(release_->body);
        const bool avail = !release_->draft && !release_->prerelease &&
                           IsUpdateAvailable(CoreVersion(), release_->tag_name);
        state_ = avail ? State::UpdateAvailable : State::UpToDate;
        return;
    }

    StartCheck();
}

void UpdateDialog::Close() noexcept {
    open_.store(false);
    CancelWorker();
}

void UpdateDialog::CancelWorker() noexcept {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void UpdateDialog::StartCheck() {
    CancelWorker();
    {
        std::scoped_lock lock(state_mutex_);
        state_ = State::Checking;
        release_.reset();
        error_text_.clear();
        note_blocks_.clear();
    }
    notes_scroll_ = {};

    const ProxySettings proxy = settings_.proxy;
    const std::string bind_iface = settings_.bind_interface;
    const auto wake = wake_cb_;

    worker_ = std::jthread([this, proxy, bind_iface, wake](std::stop_token st) {
        BindConfig bind_cfg{};
        const BindConfig* bind_ptr = nullptr;
        if (!bind_iface.empty()) {
            const auto resolved = ResolveBoundInterface(bind_iface, EnumerateNetworkInterfaces());
            bind_cfg = BindConfig{resolved.requested, resolved.ipv4, resolved.ipv6};
            bind_ptr = &bind_cfg;
        }
        const ProxySettings* proxy_ptr = proxy.enabled ? &proxy : nullptr;
        const std::vector<std::pair<std::string, std::string>> headers{
            {"Accept", "application/vnd.github+json"}};

        auto resp =
            HttpClient::Request("GET", kGitHubLatestReleaseApiUrl, headers, {},
                                std::chrono::milliseconds(10000), 3, proxy_ptr, nullptr, bind_ptr);
        if (st.stop_requested()) {
            return;
        }

        {
            std::scoped_lock lock(state_mutex_);
            if (!resp) {
                state_ = State::Error;
                error_text_ = resp.error().message;
            } else if (resp->status_code != 200) {
                state_ = State::Error;
                error_text_ = std::format("GitHub API returned HTTP {}", resp->status_code);
            } else {
                const std::string_view json(reinterpret_cast<const char*>(resp->body.data()),
                                            resp->body.size());
                auto parsed = ParseGitHubReleaseJson(json);
                if (!parsed) {
                    state_ = State::Error;
                    error_text_ = parsed.error().message;
                } else {
                    const bool avail = !parsed->draft && !parsed->prerelease &&
                                       IsUpdateAvailable(CoreVersion(), parsed->tag_name);
                    note_blocks_ = ParseReleaseNotesMarkdown(parsed->body);
                    release_ = std::move(*parsed);
                    state_ = avail ? State::UpdateAvailable : State::UpToDate;
                }
            }
        }
        if (wake) {
            wake();
        }
    });
}

void UpdateDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                        const ThemePalette& palette) {
    if (!open_.load() || canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect body = ToSkRect(ComputeDialogBodyRect(win_w, win_h));

    State st = State::Checking;
    std::optional<GitHubReleaseInfo> rel;
    std::string err;
    std::vector<MarkdownBlock> blocks;
    {
        std::scoped_lock lock(state_mutex_);
        st = state_;
        rel = release_;
        err = error_text_;
        blocks = note_blocks_;
    }

    float y = body.top();
    std::string title;
    std::string subtitle;
    ColorRgba title_color = palette.text_primary;
    if (st == State::Checking) {
        title = "Checking for updates...";
        subtitle = "Current version: v" + std::string(CoreVersion());
    } else if (st == State::UpToDate) {
        title = "Harbour is up to date";
        subtitle = "Installed v" + std::string(CoreVersion()) +
                   " (latest: " + (rel ? rel->tag_name : std::string{}) + ")";
        title_color = palette.status_seeding;
    } else if (st == State::UpdateAvailable) {
        title = "Update available: " + (rel ? rel->tag_name : std::string{});
        subtitle = "Installed v" + std::string(CoreVersion()) + " -> " +
                   (rel ? rel->tag_name : std::string{});
        title_color = palette.text_accent;
    } else {
        title = "Update check failed";
        subtitle = err.empty() ? "Unable to reach GitHub Releases" : err;
        title_color = palette.status_error;
    }

    DrawTextBox(canvas, title, fonts.header, title_color,
                SkRect::MakeXYWH(body.left(), y, body.width(), 22.0F));
    y += 24.0F;
    DrawTextBox(canvas, subtitle, fonts.small, palette.text_secondary,
                SkRect::MakeXYWH(body.left(), y, body.width(), 18.0F));
    y += 26.0F;

    notes_rect_ = SkRect::MakeLTRB(body.left(), y, body.right(), body.bottom());
    DrawInsetListFrame(canvas, notes_rect_, palette);

    const float text_w =
        std::max(80.0F, notes_rect_.width() - 22.0F - notes_scroll_.ScrollbarInset(10.0F));
    const auto wrapped = LayoutMarkdownBlocks(blocks, text_w, fonts);
    float total_h = 16.0F;
    for (const auto& wl : wrapped) {
        total_h += wl.top_pad + wl.height;
    }
    notes_scroll_.SetBounds(total_h, std::max(1.0F, notes_rect_.height() - 4.0F));
    canvas->save();
    canvas->clipRect(notes_rect_.makeInset(2.0F, 2.0F));
    if (wrapped.empty()) {
        const std::string_view empty_msg =
            st == State::Checking ? "Fetching latest release from GitHub..."
                                  : (st == State::Error ? "Check your internet or proxy settings."
                                                        : "No release notes available.");
        DrawTextBox(canvas, empty_msg, fonts.small, palette.text_muted, notes_rect_,
                    TextAlign::Center, true);
    } else {
        const SkFont h12_font = MakeCrispHeadingFont(fonts, 14.5F);
        const SkFont h3_font = MakeCrispHeadingFont(fonts, 13.0F);
        const SkFont bold_small = MakeCrispHeadingFont(fonts, fonts.small.getSize());

        float ly = notes_rect_.top() + 8.0F - notes_scroll_.offset_y;
        const float left_x = notes_rect_.left() + 10.0F;
        for (const auto& wl : wrapped) {
            ly += wl.top_pad;
            if (ly + wl.height >= notes_rect_.top() && ly <= notes_rect_.bottom() &&
                wl.kind != MarkdownBlockKind::Blank) {
                const bool is_h12 = wl.kind == MarkdownBlockKind::Heading1 ||
                                    wl.kind == MarkdownBlockKind::Heading2;
                const bool is_h3 = wl.kind == MarkdownBlockKind::Heading3;
                const float draw_h = wl.draw_divider ? (wl.height - 6.0F) : wl.height;
                if (wl.is_bullet_first) {
                    SkPaint dot;
                    dot.setAntiAlias(true);
                    dot.setColor(ToSkColor(palette.text_accent));
                    canvas->drawCircle(left_x + 5.0F, ly + draw_h * 0.5F, 2.2F, dot);
                }
                float sx = left_x + wl.indent;
                for (const auto& seg : wl.segments) {
                    if (seg.style == MarkdownSpanStyle::Code) {
                        const SkRect pill = SkRect::MakeXYWH(
                            sx + 1.0F, ly + 1.5F, std::max(10.0F, seg.width - 2.0F), draw_h - 3.0F);
                        SkPaint pbg;
                        pbg.setAntiAlias(true);
                        pbg.setColor(ToSkColor(palette.bg_elevated));
                        canvas->drawRRect(SkRRect::MakeRectXY(pill, 3.0F, 3.0F), pbg);
                        SkPaint pbd;
                        pbd.setAntiAlias(true);
                        pbd.setStyle(SkPaint::kStroke_Style);
                        pbd.setStrokeWidth(1.0F);
                        pbd.setColor(ToSkColor(palette.border_subtle));
                        canvas->drawRRect(SkRRect::MakeRectXY(pill, 3.0F, 3.0F), pbd);
                        DrawTextBox(canvas, seg.text, fonts.small, palette.text_primary, pill,
                                    TextAlign::Center, false);
                    } else {
                        const SkFont& f =
                            is_h12 ? h12_font
                                   : (is_h3 ? h3_font
                                            : (seg.style == MarkdownSpanStyle::Bold ? bold_small
                                                                                    : fonts.small));
                        const ColorRgba col = is_h12
                                                  ? palette.text_primary
                                                  : (is_h3 ? palette.text_accent
                                                           : (seg.style == MarkdownSpanStyle::Bold
                                                                  ? palette.text_primary
                                                                  : palette.text_secondary));
                        DrawTextBox(canvas, seg.text, f, col,
                                    SkRect::MakeXYWH(sx, ly, seg.width + 2.0F, draw_h),
                                    TextAlign::Left, false);
                    }
                    sx += seg.width;
                }
                if (wl.draw_divider) {
                    SkPaint div;
                    div.setColor(ToSkColor(palette.border_subtle));
                    canvas->drawLine(left_x, ly + draw_h + 2.5F, left_x + text_w,
                                     ly + draw_h + 2.5F, div);
                }
            }
            ly += wl.height;
        }
    }
    DrawScrollbar(canvas, notes_rect_, notes_scroll_, mouse_x_, mouse_y_, palette);
    canvas->restore();

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);
    const float footer_y = win_h - DialogMetrics::kFooterH + 8.0F;
    const float btn_h = DialogMetrics::kButtonH;

    recheck_btn_ = SkRect::MakeXYWH(DialogMetrics::kMargin, footer_y, 96.0F, btn_h);
    DrawToolbarButton(canvas, recheck_btn_, "Check Again", fonts.body, palette,
                      recheck_btn_.contains(mouse_x_, mouse_y_), false, st != State::Checking,
                      false);

    close_btn_ = SkRect::MakeXYWH(win_w - DialogMetrics::kMargin - 84.0F, footer_y, 84.0F, btn_h);
    DrawToolbarButton(canvas, close_btn_, "Close", fonts.body, palette,
                      close_btn_.contains(mouse_x_, mouse_y_), false, true, false);

    if (rel.has_value() && st != State::Checking) {
        release_page_btn_ =
            SkRect::MakeXYWH(close_btn_.left() - 8.0F - 104.0F, footer_y, 104.0F, btn_h);
        DrawToolbarButton(canvas, release_page_btn_, "Release Page", fonts.body, palette,
                          release_page_btn_.contains(mouse_x_, mouse_y_), false, true, false);
        if (st == State::UpdateAvailable) {
            download_btn_ =
                SkRect::MakeXYWH(release_page_btn_.left() - 8.0F - 126.0F, footer_y, 126.0F, btn_h);
            DrawToolbarButton(canvas, download_btn_, "Download Update", fonts.body, palette,
                              download_btn_.contains(mouse_x_, mouse_y_), false, true, true);
        } else {
            download_btn_ = SkRect::MakeEmpty();
        }
    } else {
        release_page_btn_ = SkRect::MakeEmpty();
        download_btn_ = SkRect::MakeEmpty();
    }
}

bool UpdateDialog::OnMouseMove(float x, float y) {
    if (!open_.load()) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    if (notes_scroll_.scrollbar_dragging &&
        notes_scroll_.UpdateScrollbarDrag(
            ScrollState::ScrollbarTrackRect(UiRect{notes_rect_.left(), notes_rect_.top(),
                                                   notes_rect_.width(), notes_rect_.height()}),
            y)) {
        return true;
    }
    return true;
}

bool UpdateDialog::OnMouseDown(float x, float y, const OpenUrlCallback& open_url) {
    if (!open_.load()) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    if (notes_scroll_.BeginScrollbarDrag(
            ScrollState::ScrollbarTrackRect(UiRect{notes_rect_.left(), notes_rect_.top(),
                                                   notes_rect_.width(), notes_rect_.height()}),
            x, y)) {
        return false;
    }
    if (close_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (recheck_btn_.contains(x, y)) {
        State st{};
        {
            std::scoped_lock lock(state_mutex_);
            st = state_;
        }
        if (st != State::Checking) {
            StartCheck();
        }
        return false;
    }
    if (download_btn_.contains(x, y) && open_url) {
        std::string url;
        {
            std::scoped_lock lock(state_mutex_);
            if (release_) {
                url =
                    !release_->installer_url.empty() ? release_->installer_url : release_->html_url;
            }
        }
        if (!url.empty()) {
            open_url(url);
        }
        return false;
    }
    if (release_page_btn_.contains(x, y) && open_url) {
        std::string url;
        {
            std::scoped_lock lock(state_mutex_);
            if (release_) {
                url = release_->html_url;
            }
        }
        if (!url.empty()) {
            open_url(url);
        }
        return false;
    }
    return false;
}

bool UpdateDialog::OnMouseWheel(float delta_y) {
    if (!open_.load()) {
        return false;
    }
    if (notes_rect_.contains(mouse_x_, mouse_y_)) {
        notes_scroll_.ScrollBy(-delta_y * 36.0F);
        return true;
    }
    return false;
}

bool UpdateDialog::OnKeyDown(std::uint32_t vk) {
    if (!open_.load()) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        Close();
        return true;
    }
    return false;
}

CursorShape UpdateDialog::CursorForPoint(float x, float y) const noexcept {
    if (close_btn_.contains(x, y) || recheck_btn_.contains(x, y) || download_btn_.contains(x, y) ||
        release_page_btn_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

} // namespace harbour
