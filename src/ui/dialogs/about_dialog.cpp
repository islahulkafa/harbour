#include "ui/dialogs/about_dialog.hpp"

#include "core/version.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

constexpr float kHorizontalPad = 20.0F;
constexpr float kHeaderHeight = 94.0F;
constexpr float kLicenseHeaderHeight = 58.0F;
constexpr float kLogoSize = 48.0F;
constexpr float kInfoRowHeight = 28.0F;
constexpr float kLibRowHeight = 22.0F;
constexpr float kKeyColWidth = 76.0F;
constexpr float kLinkHitPadX = 2.0F;

constexpr std::string_view kMitBody =
    "Permission is hereby granted, free of charge, to any person obtaining a copy "
    "of this software and associated documentation files (the \"Software\"), to deal "
    "in the Software without restriction, including without limitation the rights "
    "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell "
    "copies of the Software, and to permit persons to whom the Software is "
    "furnished to do so, subject to the following conditions:\n\n"
    "The above copyright notice and this permission notice shall be included in all "
    "copies or substantial portions of the Software.\n\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR "
    "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, "
    "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE "
    "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER "
    "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, "
    "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE "
    "SOFTWARE.";

constexpr std::string_view kBsd3Body =
    "Redistribution and use in source and binary forms, with or without "
    "modification, are permitted provided that the following conditions are met:\n\n"
    "* Redistributions of source code must retain the above copyright notice, this "
    "list of conditions and the following disclaimer.\n\n"
    "* Redistributions in binary form must reproduce the above copyright notice, "
    "this list of conditions and the following disclaimer in the documentation "
    "and/or other materials provided with the distribution.\n\n"
    "* Neither the name of the copyright holder nor the names of its contributors "
    "may be used to endorse or promote products derived from this software without "
    "specific prior written permission.\n\n"
    "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" "
    "AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE "
    "IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE "
    "DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE "
    "FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL "
    "DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR "
    "SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER "
    "CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, "
    "OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE "
    "OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.";

constexpr std::string_view kDualApacheNote =
    "\n\nAlso available under the Apache License, Version 2.0 at your option.";

struct InfoRow {
    std::string_view key;
    std::string_view value;
    bool is_link{false};
};

struct LibraryEntry {
    std::string_view name;
    std::string_view spdx;
    std::string_view copyright;
    bool bsd3{false};
    bool dual_apache{false};
};

constexpr std::array<LibraryEntry, 8> kLibraries{{
    {"Skia", "BSD-3-Clause", "Copyright (c) 2011 Google Inc. All rights reserved.", true, false},
    {"Yoga", "MIT", "MIT License\nCopyright (c) Facebook, Inc. and its affiliates.", false, false},
    {"flate2", "MIT OR Apache-2.0", "MIT License\nCopyright (c) 2014-2026 Alex Crichton", false,
     true},
    {"num-bigint", "MIT OR Apache-2.0",
     "MIT License\nCopyright (c) 2014 The Rust Project Developers", false, true},
    {"roxmltree", "MIT OR Apache-2.0", "MIT License\nCopyright (c) 2018 Yevhenii Reizner", false,
     true},
    {"serde_json", "MIT OR Apache-2.0", "MIT License", false, true},
    {"sha1", "MIT OR Apache-2.0",
     "MIT License\nCopyright (c) 2006-2009 Graydon Hoare\n"
     "Copyright (c) 2009-2013 Mozilla Foundation\nCopyright (c) 2016 Artyom Pavlov",
     false, true},
    {"sha2", "MIT OR Apache-2.0",
     "MIT License\nCopyright (c) 2006-2009 Graydon Hoare\n"
     "Copyright (c) 2009-2013 Mozilla Foundation\nCopyright (c) 2016 Artyom Pavlov",
     false, true},
}};

[[nodiscard]] SkFont MakeTitleFont(const SkFont& header_font, float size) {
    SkFont f = header_font;
    f.setSize(size);
    return f;
}

[[nodiscard]] std::string BuildLicenseText(const LibraryEntry& lib) {
    std::string out(lib.copyright);
    out += "\n\n";
    out += lib.bsd3 ? kBsd3Body : kMitBody;
    if (lib.dual_apache) {
        out += kDualApacheNote;
    }
    return out;
}

[[nodiscard]] std::vector<std::string> WrapTextLines(std::string_view text, const SkFont& font,
                                                     float max_width) {
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = text.size();
        }
        const std::string_view para = text.substr(pos, nl - pos);
        if (para.empty()) {
            lines.emplace_back();
        } else {
            std::string current;
            std::size_t wpos = 0;
            while (wpos < para.size()) {
                while (wpos < para.size() && para[wpos] == ' ') {
                    ++wpos;
                }
                if (wpos >= para.size()) {
                    break;
                }
                std::size_t wend = para.find(' ', wpos);
                if (wend == std::string_view::npos) {
                    wend = para.size();
                }
                const std::string_view word = para.substr(wpos, wend - wpos);
                const std::string candidate =
                    current.empty() ? std::string(word) : current + " " + std::string(word);
                const float w =
                    font.measureText(candidate.data(), candidate.size(), SkTextEncoding::kUTF8);
                if (!current.empty() && w > max_width) {
                    lines.push_back(std::move(current));
                    current = std::string(word);
                } else {
                    current = candidate;
                }
                wpos = wend;
            }
            if (!current.empty()) {
                lines.push_back(std::move(current));
            }
        }
        if (nl == text.size()) {
            break;
        }
        pos = nl + 1;
    }
    return lines;
}

} // namespace

void AboutDialog::Open() noexcept {
    open_ = true;
    selected_lib_.reset();
    hovered_ = HoverTarget::None;
    hovered_lib_ = 0;
    copied_until_ = {};
    license_scroll_ = ScrollState{};
}

void AboutDialog::MarkCopied() noexcept {
    copied_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
}

std::string AboutDialog::BuildSystemInfoText() {
    std::string out;
    out += "Harbour ";
    out += CoreVersion();
    out += " (Windows x64)\n";
    out += "License: GPL-3.0-or-later\n";
    out += "Source: ";
    out += kSourceUrl;
    return out;
}

void AboutDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                       const ThemePalette& palette) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    if (selected_lib_.has_value() && *selected_lib_ < kLibraries.size()) {
        DrawLicenseView(canvas, win_w, win_h, fonts, palette);
    } else {
        DrawMainView(canvas, win_w, win_h, fonts, palette);
    }
}

void AboutDialog::DrawMainView(SkCanvas* canvas, float win_w, float win_h, const DialogFonts& fonts,
                               const ThemePalette& palette) {
    canvas->clear(ToSkColor(palette.bg_surface));

    const SkRect header_band = SkRect::MakeXYWH(0.0F, 0.0F, win_w, kHeaderHeight);
    SkPaint header_bg;
    header_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(header_band, header_bg);

    SkPaint rule_paint;
    rule_paint.setColor(ToSkColor(palette.border_subtle));
    rule_paint.setStrokeWidth(1.0F);
    canvas->drawLine(0.0F, kHeaderHeight - 0.5F, win_w, kHeaderHeight - 0.5F, rule_paint);

    const SkRect logo_rect =
        SkRect::MakeXYWH(kHorizontalPad, (kHeaderHeight - kLogoSize) * 0.5F, kLogoSize, kLogoSize);
    DrawHarbourLogo(canvas, logo_rect, palette);

    const float text_x = logo_rect.right() + 16.0F;
    const float text_w = std::max(80.0F, win_w - kHorizontalPad - text_x);

    const SkFont title_font = MakeTitleFont(fonts.header, 20.0F);
    DrawTextBox(canvas, "Harbour", title_font, palette.text_primary,
                SkRect::MakeXYWH(text_x, 18.0F, text_w, 26.0F), TextAlign::Left, false);
    DrawTextBox(canvas, "BitTorrent client for Windows", fonts.small, palette.text_secondary,
                SkRect::MakeXYWH(text_x, 45.0F, text_w, 17.0F), TextAlign::Left, true);

    const std::string version_label = std::string("Version ") + std::string(CoreVersion());
    const float ver_w =
        fonts.small.measureText(version_label.data(), version_label.size(), SkTextEncoding::kUTF8);
    DrawTextBox(canvas, version_label, fonts.small, palette.text_accent,
                SkRect::MakeXYWH(text_x, 63.0F, ver_w + 4.0F, 17.0F), TextAlign::Left, false);
    DrawTextBox(canvas, "Windows x64", fonts.small, palette.text_muted,
                SkRect::MakeXYWH(text_x + ver_w + 12.0F, 63.0F,
                                 std::max(0.0F, text_w - ver_w - 12.0F), 17.0F),
                TextAlign::Left, true);

    static constexpr std::array<InfoRow, 2> kRows{{
        {"License", "GPL-3.0-or-later", false},
        {"Source", "github.com/islahulkafa/harbour", true},
    }};

    const float val_x = kHorizontalPad + kKeyColWidth + 8.0F;
    const float val_w = std::max(80.0F, win_w - kHorizontalPad - val_x);
    float row_y = kHeaderHeight + 10.0F;
    source_link_ = SkRect::MakeEmpty();

    for (std::size_t i = 0; i < kRows.size(); ++i) {
        const auto& row = kRows[i];
        if (i > 0U) {
            canvas->drawLine(kHorizontalPad, row_y + 0.5F, win_w - kHorizontalPad, row_y + 0.5F,
                             rule_paint);
        }

        DrawTextBox(canvas, row.key, fonts.small, palette.text_muted,
                    SkRect::MakeXYWH(kHorizontalPad, row_y, kKeyColWidth, kInfoRowHeight),
                    TextAlign::Left, false);

        if (row.is_link) {
            const float link_w =
                std::min(val_w, fonts.small.measureText(row.value.data(), row.value.size(),
                                                        SkTextEncoding::kUTF8));
            source_link_ = SkRect::MakeXYWH(val_x - kLinkHitPadX, row_y + 4.0F,
                                            link_w + 2.0F * kLinkHitPadX, kInfoRowHeight - 8.0F);
            DrawTextBox(canvas, row.value, fonts.small, palette.text_accent,
                        SkRect::MakeXYWH(val_x, row_y, val_w, kInfoRowHeight), TextAlign::Left,
                        true);
            if (hovered_ == HoverTarget::SourceLink) {
                SkPaint underline;
                underline.setColor(ToSkColor(palette.text_accent));
                underline.setStrokeWidth(1.0F);
                const float ul_y = row_y + kInfoRowHeight * 0.5F + 6.5F;
                canvas->drawLine(val_x, ul_y, val_x + link_w, ul_y, underline);
            }
        } else {
            DrawTextBox(canvas, row.value, fonts.small, palette.text_primary,
                        SkRect::MakeXYWH(val_x, row_y, val_w, kInfoRowHeight), TextAlign::Left,
                        true);
        }
        row_y += kInfoRowHeight;
    }

    const float label_y = row_y + 12.0F;
    DrawTextBox(canvas, "Libraries", fonts.small, palette.text_muted,
                SkRect::MakeXYWH(kHorizontalPad, label_y, win_w - 2.0F * kHorizontalPad, 16.0F),
                TextAlign::Left, false);

    const float list_top = label_y + 20.0F;
    const float list_h = static_cast<float>(kLibraries.size()) * kLibRowHeight + 2.0F;
    const SkRect list_rect =
        SkRect::MakeXYWH(kHorizontalPad, list_top, win_w - 2.0F * kHorizontalPad, list_h);
    DrawInsetListFrame(canvas, list_rect, palette);

    lib_rects_.clear();
    lib_rects_.reserve(kLibraries.size());
    float ly = list_rect.top() + 1.0F;
    for (std::size_t i = 0; i < kLibraries.size(); ++i) {
        const auto& lib = kLibraries[i];
        const SkRect r =
            SkRect::MakeXYWH(list_rect.left() + 1.0F, ly, list_rect.width() - 2.0F, kLibRowHeight);
        lib_rects_.push_back(r);

        if (hovered_ == HoverTarget::LibraryRow && hovered_lib_ == i) {
            SkPaint hover_bg;
            hover_bg.setColor(ToSkColor(palette.bg_elevated));
            canvas->drawRect(r, hover_bg);
        }
        if (i > 0U) {
            canvas->drawLine(r.left() + 8.0F, r.top() + 0.5F, r.right() - 8.0F, r.top() + 0.5F,
                             rule_paint);
        }

        const float name_x = r.left() + 10.0F;
        const float chev_size = 11.0F;
        const float chev_x = r.right() - 10.0F - chev_size;
        const SkRect chev_r =
            SkRect::MakeXYWH(chev_x, r.centerY() - chev_size * 0.5F, chev_size, chev_size);
        const float spdx_w =
            fonts.small.measureText(lib.spdx.data(), lib.spdx.size(), SkTextEncoding::kUTF8) + 4.0F;
        const float spdx_x = chev_x - 6.0F - spdx_w;

        DrawTextBox(canvas, lib.name, fonts.small, palette.text_primary,
                    SkRect::MakeLTRB(name_x, r.top(), spdx_x - 8.0F, r.bottom()), TextAlign::Left,
                    true);
        DrawTextBox(canvas, lib.spdx, fonts.small, palette.text_muted,
                    SkRect::MakeLTRB(spdx_x, r.top(), chev_x - 6.0F, r.bottom()), TextAlign::Right,
                    false);
        DrawIcon(canvas, IconId::ChevronRight, chev_r,
                 (hovered_ == HoverTarget::LibraryRow && hovered_lib_ == i) ? palette.text_primary
                                                                            : palette.text_muted,
                 1.4F);
        ly += kLibRowHeight;
    }

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);

    const float btn_y = win_h - DialogMetrics::kFooterH +
                        (DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F;
    const bool show_copied = copied_until_ != std::chrono::steady_clock::time_point{} &&
                             std::chrono::steady_clock::now() < copied_until_;
    copy_btn_ = SkRect::MakeXYWH(DialogMetrics::kMargin, btn_y, 78.0F, DialogMetrics::kButtonH);
    update_btn_ =
        SkRect::MakeXYWH(copy_btn_.right() + 8.0F, btn_y, 126.0F, DialogMetrics::kButtonH);
    back_btn_ = SkRect::MakeEmpty();
    license_area_ = SkRect::MakeEmpty();

    const auto [_, ok_r] = ComputeDialogFooterButtons(win_w, win_h, 80.0F, 0.0F);
    ok_btn_ = ToSkRect(ok_r);

    DrawToolbarButton(canvas, copy_btn_, show_copied ? "Copied" : "Copy Info", fonts.body, palette,
                      hovered_ == HoverTarget::CopyInfo, false, true, false);
    DrawToolbarButton(canvas, update_btn_, "Check for Updates", fonts.body, palette,
                      hovered_ == HoverTarget::CheckUpdates, false, true, false);
    DrawToolbarButton(canvas, ok_btn_, "OK", fonts.body, palette, hovered_ == HoverTarget::Ok,
                      false, true, true);
}

void AboutDialog::DrawLicenseView(SkCanvas* canvas, float win_w, float win_h,
                                  const DialogFonts& fonts, const ThemePalette& palette) {
    const auto& lib = kLibraries[*selected_lib_];
    canvas->clear(ToSkColor(palette.bg_surface));

    const SkRect header_band = SkRect::MakeXYWH(0.0F, 0.0F, win_w, kLicenseHeaderHeight);
    SkPaint header_bg;
    header_bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRect(header_band, header_bg);

    SkPaint rule_paint;
    rule_paint.setColor(ToSkColor(palette.border_subtle));
    rule_paint.setStrokeWidth(1.0F);
    canvas->drawLine(0.0F, kLicenseHeaderHeight - 0.5F, win_w, kLicenseHeaderHeight - 0.5F,
                     rule_paint);

    const float text_w = std::max(80.0F, win_w - 2.0F * kHorizontalPad);
    const SkFont title_font = MakeTitleFont(fonts.header, 16.0F);
    DrawTextBox(canvas, lib.name, title_font, palette.text_primary,
                SkRect::MakeXYWH(kHorizontalPad, 12.0F, text_w, 22.0F), TextAlign::Left, true);
    DrawTextBox(canvas, lib.spdx, fonts.small, palette.text_muted,
                SkRect::MakeXYWH(kHorizontalPad, 34.0F, text_w, 16.0F), TextAlign::Left, true);

    const float area_top = kLicenseHeaderHeight + 12.0F;
    const float area_bottom = win_h - DialogMetrics::kFooterH - 12.0F;
    license_area_ = SkRect::MakeLTRB(kHorizontalPad, area_top, win_w - kHorizontalPad, area_bottom);
    DrawInsetListFrame(canvas, license_area_, palette);

    const float pad = 10.0F;
    const float wrap_w = std::max(80.0F, license_area_.width() - 2.0F * pad - 10.0F);
    const std::string text = BuildLicenseText(lib);
    const auto lines = WrapTextLines(text, fonts.small, wrap_w);
    constexpr float kLineH = 16.0F;
    const float content_h = static_cast<float>(lines.size()) * kLineH + 2.0F * pad;

    license_scroll_.SetBounds(content_h, license_area_.height());

    canvas->save();
    canvas->clipRect(license_area_.makeInset(1.0F, 1.0F));
    float ly = license_area_.top() + pad - license_scroll_.offset_y;
    for (const auto& line : lines) {
        if (ly + kLineH >= license_area_.top() && ly <= license_area_.bottom()) {
            if (!line.empty()) {
                DrawTextBox(canvas, line, fonts.small, palette.text_primary,
                            SkRect::MakeXYWH(license_area_.left() + pad, ly, wrap_w, kLineH),
                            TextAlign::Left, false);
            }
        }
        ly += kLineH;
    }
    canvas->restore();

    DrawScrollbar(canvas, license_area_, license_scroll_, -1.0F, -1.0F, palette);

    DrawClassicDialogFooter(canvas, win_w, win_h, palette);

    const float btn_y = win_h - DialogMetrics::kFooterH +
                        (DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F;
    back_btn_ = SkRect::MakeXYWH(DialogMetrics::kMargin, btn_y, 76.0F, DialogMetrics::kButtonH);
    copy_btn_ = SkRect::MakeEmpty();
    update_btn_ = SkRect::MakeEmpty();
    source_link_ = SkRect::MakeEmpty();
    lib_rects_.clear();

    const auto [_, ok_r] = ComputeDialogFooterButtons(win_w, win_h, 80.0F, 0.0F);
    ok_btn_ = ToSkRect(ok_r);

    DrawToolbarButton(canvas, back_btn_, "Back", fonts.body, palette, hovered_ == HoverTarget::Back,
                      false, true, false);
    DrawToolbarButton(canvas, ok_btn_, "OK", fonts.body, palette, hovered_ == HoverTarget::Ok,
                      false, true, true);
}

bool AboutDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    if (selected_lib_.has_value() && license_scroll_.scrollbar_dragging) {
        const UiRect area{license_area_.left(), license_area_.top(), license_area_.width(),
                          license_area_.height()};
        const UiRect track = ScrollState::ScrollbarTrackRect(area);
        license_scroll_.UpdateScrollbarDrag(track, y);
        return true;
    }

    HoverTarget next = HoverTarget::None;
    std::size_t next_lib = 0;
    if (ok_btn_.contains(x, y)) {
        next = HoverTarget::Ok;
    } else if (selected_lib_.has_value()) {
        if (back_btn_.contains(x, y)) {
            next = HoverTarget::Back;
        }
    } else {
        if (copy_btn_.contains(x, y)) {
            next = HoverTarget::CopyInfo;
        } else if (update_btn_.contains(x, y)) {
            next = HoverTarget::CheckUpdates;
        } else if (source_link_.contains(x, y)) {
            next = HoverTarget::SourceLink;
        } else {
            for (std::size_t i = 0; i < lib_rects_.size(); ++i) {
                if (lib_rects_[i].contains(x, y)) {
                    next = HoverTarget::LibraryRow;
                    next_lib = i;
                    break;
                }
            }
        }
    }

    if (next != hovered_ || (next == HoverTarget::LibraryRow && next_lib != hovered_lib_)) {
        hovered_ = next;
        hovered_lib_ = next_lib;
        return true;
    }
    return false;
}

AboutDialog::Action AboutDialog::OnMouseDown(float x, float y) {
    if (!open_) {
        return Action::None;
    }
    if (ok_btn_.contains(x, y)) {
        Close();
        return Action::Close;
    }
    if (selected_lib_.has_value()) {
        if (back_btn_.contains(x, y)) {
            selected_lib_.reset();
            hovered_ = HoverTarget::None;
            license_scroll_ = ScrollState{};
            return Action::None;
        }
        if (license_area_.contains(x, y)) {
            const UiRect area{license_area_.left(), license_area_.top(), license_area_.width(),
                              license_area_.height()};
            const UiRect track = ScrollState::ScrollbarTrackRect(area);
            if (license_scroll_.BeginScrollbarDrag(track, x, y)) {
                return Action::None;
            }
        }
        return Action::None;
    }
    if (copy_btn_.contains(x, y)) {
        MarkCopied();
        return Action::CopyInfo;
    }
    if (update_btn_.contains(x, y)) {
        Close();
        return Action::CheckUpdates;
    }
    if (source_link_.contains(x, y)) {
        return Action::OpenSource;
    }
    for (std::size_t i = 0; i < lib_rects_.size() && i < kLibraries.size(); ++i) {
        if (lib_rects_[i].contains(x, y)) {
            selected_lib_ = i;
            hovered_ = HoverTarget::None;
            license_scroll_ = ScrollState{};
            return Action::None;
        }
    }
    return Action::None;
}

bool AboutDialog::OnMouseWheel(float delta_y) {
    if (!open_ || !selected_lib_.has_value()) {
        return false;
    }
    license_scroll_.ScrollBy(-delta_y * 36.0F);
    return true;
}

bool AboutDialog::OnKeyDown(std::uint32_t vk) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE && selected_lib_.has_value()) {
        selected_lib_.reset();
        hovered_ = HoverTarget::None;
        license_scroll_ = ScrollState{};
        return false;
    }
    if (vk == VK_ESCAPE || vk == VK_RETURN) {
        Close();
        return true;
    }
    return false;
}

CursorShape AboutDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (ok_btn_.contains(x, y)) {
        return CursorShape::Hand;
    }
    if (selected_lib_.has_value()) {
        return back_btn_.contains(x, y) ? CursorShape::Hand : CursorShape::Arrow;
    }
    if (copy_btn_.contains(x, y) || update_btn_.contains(x, y) || source_link_.contains(x, y)) {
        return CursorShape::Hand;
    }
    for (const auto& r : lib_rects_) {
        if (r.contains(x, y)) {
            return CursorShape::Hand;
        }
    }
    return CursorShape::Arrow;
}

} // namespace harbour
