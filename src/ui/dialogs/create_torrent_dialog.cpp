#include "ui/dialogs/create_torrent_dialog.hpp"

#include "torrent/torrent_creator.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace harbour {

namespace {

struct PieceChoice {
    std::uint32_t bytes;
    std::string_view label;
};

constexpr std::array<PieceChoice, 12> kPieceChoices{{{0U, "Auto"},
                                                     {16384U, "16 KiB"},
                                                     {32768U, "32 KiB"},
                                                     {65536U, "64 KiB"},
                                                     {131072U, "128 KiB"},
                                                     {262144U, "256 KiB"},
                                                     {524288U, "512 KiB"},
                                                     {1048576U, "1 MiB"},
                                                     {2097152U, "2 MiB"},
                                                     {4194304U, "4 MiB"},
                                                     {8388608U, "8 MiB"},
                                                     {16777216U, "16 MiB"}}};

[[nodiscard]] std::vector<std::vector<std::string>> ParseTrackersText(std::string_view raw) {
    std::vector<std::vector<std::string>> tiers;
    std::string normalized(raw);
    for (char& c : normalized) {
        if (c == ',' || c == ';') {
            c = ' ';
        }
    }
    std::istringstream iss(normalized);
    std::string tok;
    while (iss >> tok) {
        tiers.push_back({tok});
    }
    return tiers;
}

} // namespace

CreateTorrentDialog::~CreateTorrentDialog() { CancelBuild(); }

void CreateTorrentDialog::SetProgressWakeCallback(std::function<void()> cb) {
    wake_cb_ = std::move(cb);
}

void CreateTorrentDialog::Open() {
    CancelBuild();
    source_input_.SetText({});
    source_input_.placeholder = "Select file or folder";
    trackers_input_.SetText({});
    trackers_input_.placeholder = "Tracker URLs (space or comma separated)";
    webseeds_input_.SetText({});
    webseeds_input_.placeholder = "WebSeed HTTP/HTTPS URLs (optional)";
    comment_input_.SetText({});
    comment_input_.placeholder = "Optional comment";
    BlurAll();
    source_input_.Focus(true);
    piece_size_idx_ = 0U;
    is_private_ = false;
    start_seeding_ = true;
    private_anim_.Snap(0.0F);
    seed_anim_.Snap(1.0F);
    progress_.store(0.0F);
    {
        std::scoped_lock lock(result_mutex_);
        error_text_.clear();
        submission_.reset();
    }
    open_ = true;
}

void CreateTorrentDialog::Close() noexcept {
    CancelBuild();
    open_ = false;
}

void CreateTorrentDialog::CancelBuild() noexcept {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    building_.store(false);
}

void CreateTorrentDialog::BlurAll() noexcept {
    source_input_.Blur();
    trackers_input_.Blur();
    webseeds_input_.Blur();
    comment_input_.Blur();
}

void CreateTorrentDialog::Draw(SkCanvas* canvas, float win_w, float win_h, const SkFont& body_font,
                               const ThemePalette& palette, bool cursor_visible) {
    if (!open_ || canvas == nullptr) {
        return;
    }
    win_w_ = win_w;
    win_h_ = win_h;

    canvas->clear(ToSkColor(palette.bg_surface));
    const SkRect content = SkRect::MakeLTRB(20.0F, 16.0F, std::max(40.0F, win_w - 20.0F),
                                            std::max(40.0F, win_h - 16.0F));

    float y = content.top();
    DrawTextBox(canvas, "Source file or folder", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
    y += 20.0F;
    source_rect_ = SkRect::MakeXYWH(content.left(), y, content.width() - 164.0F, 32.0F);
    file_btn_ = SkRect::MakeXYWH(source_rect_.right() + 8.0F, y, 74.0F, 32.0F);
    folder_btn_ = SkRect::MakeXYWH(file_btn_.right() + 8.0F, y, 74.0F, 32.0F);
    DrawSearchInput(canvas, source_rect_, source_input_, body_font, palette, cursor_visible, false,
                    !building_.load());
    DrawToolbarButton(canvas, file_btn_, "File", body_font, palette,
                      !building_.load() && file_btn_.contains(mouse_x_, mouse_y_), false,
                      !building_.load());
    DrawToolbarButton(canvas, folder_btn_, "Folder", body_font, palette,
                      !building_.load() && folder_btn_.contains(mouse_x_, mouse_y_), false,
                      !building_.load());
    y += 44.0F;

    const float col_half_w = (content.width() - 16.0F) * 0.5F;
    DrawTextBox(canvas, "Piece size", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left(), y, 80.0F, 32.0F), TextAlign::Left, false);
    piece_btn_ = SkRect::MakeXYWH(content.left() + col_half_w - 130.0F, y, 130.0F, 32.0F);
    DrawTextBox(canvas, "Format", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left() + col_half_w + 16.0F, y, 64.0F, 32.0F),
                TextAlign::Left, false);
    format_btn_ = SkRect::MakeXYWH(content.right() - 156.0F, y, 156.0F, 32.0F);
    DrawDropdownTrigger(canvas, piece_btn_, kPieceChoices[piece_size_idx_].label, body_font,
                        palette, !building_.load() && piece_btn_.contains(mouse_x_, mouse_y_),
                        dropdown_.open && dropdown_.id == 1, !building_.load());
    const std::string_view fmt_label =
        version_ == TorrentVersion::Hybrid
            ? "Hybrid (v1 + v2)"
            : (version_ == TorrentVersion::V2 ? "v2 only" : "v1 only");
    DrawDropdownTrigger(canvas, format_btn_, fmt_label, body_font, palette,
                        !building_.load() && format_btn_.contains(mouse_x_, mouse_y_),
                        dropdown_.open && dropdown_.id == 2, !building_.load());
    y += 44.0F;

    DrawTextBox(canvas, "Trackers", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
    y += 20.0F;
    trackers_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 32.0F);
    DrawSearchInput(canvas, trackers_rect_, trackers_input_, body_font, palette, cursor_visible);
    y += 40.0F;

    DrawTextBox(canvas, "WebSeeds (BEP 19 HTTP/HTTPS)", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
    y += 20.0F;
    webseeds_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 32.0F);
    DrawSearchInput(canvas, webseeds_rect_, webseeds_input_, body_font, palette, cursor_visible);
    y += 40.0F;

    DrawTextBox(canvas, "Comment", body_font, palette.text_secondary,
                SkRect::MakeXYWH(content.left(), y, content.width(), 16.0F));
    y += 20.0F;
    comment_rect_ = SkRect::MakeXYWH(content.left(), y, content.width(), 32.0F);
    DrawSearchInput(canvas, comment_rect_, comment_input_, body_font, palette, cursor_visible);
    y += 42.0F;

    const float half_w = content.width() * 0.5F - 8.0F;
    private_box_ = SkRect::MakeXYWH(content.left(), y, half_w, 28.0F);
    seed_box_ = SkRect::MakeXYWH(content.left() + half_w + 16.0F, y, half_w, 28.0F);
    private_anim_.SetTarget(is_private_ ? 1.0F : 0.0F);
    seed_anim_.SetTarget(start_seeding_ ? 1.0F : 0.0F);
    DrawCheckbox(canvas, private_box_, is_private_, "Private torrent", body_font, palette,
                 private_anim_.current);
    DrawCheckbox(canvas, seed_box_, start_seeding_, "Start seeding immediately", body_font, palette,
                 seed_anim_.current);
    y += 40.0F;

    const bool is_building = building_.load();
    if (is_building) {
        const float p = std::clamp(progress_.load(), 0.0F, 1.0F);
        const SkRect bar = SkRect::MakeXYWH(content.left(), y, content.width(), 10.0F);
        SkPaint track;
        track.setColor(ToSkColor(palette.bg_elevated));
        canvas->drawRRect(SkRRect::MakeRectXY(bar, 2.0F, 2.0F), track);

        if (p > 0.0F) {
            const SkRect fill_r =
                SkRect::MakeXYWH(bar.left(), bar.top(), bar.width() * p, bar.height());
            SkPaint fill;
            fill.setColor(ToSkColor(palette.accent_primary));
            canvas->drawRRect(SkRRect::MakeRectXY(fill_r, 2.0F, 2.0F), fill);
        }
        DrawTextBox(canvas, std::format("Hashing pieces... {:.0f}%", p * 100.0F), body_font,
                    palette.text_secondary,
                    SkRect::MakeXYWH(content.left(), y + 14.0F, content.width(), 18.0F));
    } else {
        std::string err;
        {
            std::scoped_lock lock(result_mutex_);
            err = error_text_;
        }
        if (!err.empty()) {
            DrawTextBox(canvas, err, body_font, palette.status_error,
                        SkRect::MakeXYWH(content.left(), y, content.width(), 20.0F));
        }
    }

    ok_btn_ = SkRect::MakeXYWH(content.right() - 108.0F, content.bottom() - 32.0F, 108.0F, 32.0F);
    cancel_btn_ = SkRect::MakeXYWH(ok_btn_.left() - 104.0F, content.bottom() - 32.0F, 96.0F, 32.0F);
    DrawDialogFooter(canvas, content, ok_btn_.top() - 12.0F, palette);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", body_font, palette,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true);
    DrawToolbarButton(canvas, ok_btn_, is_building ? "Hashing..." : "Create", body_font, palette,
                      !is_building && ok_btn_.contains(mouse_x_, mouse_y_), false, !is_building,
                      true);
    if (dropdown_.open) {
        DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, body_font, palette);
    }
}

CursorShape CreateTorrentDialog::CursorForPoint(float x, float y) const noexcept {
    if (!open_) {
        return CursorShape::Arrow;
    }
    if (building_.load()) {
        return cancel_btn_.contains(x, y) ? CursorShape::Hand : CursorShape::Arrow;
    }
    if (dropdown_.open) {
        if (dropdown_.HitTestItem(x, y).has_value() || dropdown_.trigger_rect.Contains(x, y)) {
            return CursorShape::Hand;
        }
        return CursorShape::Arrow;
    }
    if (source_rect_.contains(x, y) || trackers_rect_.contains(x, y) ||
        webseeds_rect_.contains(x, y) || comment_rect_.contains(x, y)) {
        return CursorShape::IBeam;
    }
    if (file_btn_.contains(x, y) || folder_btn_.contains(x, y) || piece_btn_.contains(x, y) ||
        format_btn_.contains(x, y) || private_box_.contains(x, y) || seed_box_.contains(x, y) ||
        ok_btn_.contains(x, y) || cancel_btn_.contains(x, y)) {
        return CursorShape::Hand;
    }
    return CursorShape::Arrow;
}

bool CreateTorrentDialog::OnMouseMove(float x, float y) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;
    return true;
}

bool CreateTorrentDialog::OnMouseDown(
    float x, float y, const std::function<std::optional<std::filesystem::path>()>& pick_file,
    const std::function<std::optional<std::filesystem::path>()>& pick_folder,
    const std::function<std::optional<std::filesystem::path>(const std::wstring&)>&
        pick_save_torrent) {
    if (!open_) {
        return false;
    }
    mouse_x_ = x;
    mouse_y_ = y;

    if (cancel_btn_.contains(x, y)) {
        Close();
        return true;
    }
    if (building_.load()) {
        return true;
    }
    if (dropdown_.open) {
        const bool same_trigger = (dropdown_.id == 1 && piece_btn_.contains(x, y)) ||
                                  (dropdown_.id == 2 && format_btn_.contains(x, y));
        if (same_trigger) {
            dropdown_.Close();
            return true;
        }
        if (const auto hit = dropdown_.HitTestItem(x, y)) {
            if (dropdown_.id == 1 && *hit < kPieceChoices.size()) {
                piece_size_idx_ = *hit;
            } else if (dropdown_.id == 2) {
                if (*hit == 0U)
                    version_ = TorrentVersion::Hybrid;
                else if (*hit == 1U)
                    version_ = TorrentVersion::V2;
                else
                    version_ = TorrentVersion::V1;
            }
            dropdown_.Close();
            return true;
        }
        const bool other_trigger = piece_btn_.contains(x, y) || format_btn_.contains(x, y);
        dropdown_.Close();
        if (!other_trigger) {
            return true;
        }
    }

    if (source_rect_.contains(x, y)) {
        BlurAll();
        source_input_.Focus();
        return true;
    }
    if (trackers_rect_.contains(x, y)) {
        BlurAll();
        trackers_input_.Focus();
        return true;
    }
    if (webseeds_rect_.contains(x, y)) {
        BlurAll();
        webseeds_input_.Focus();
        return true;
    }
    if (comment_rect_.contains(x, y)) {
        BlurAll();
        comment_input_.Focus();
        return true;
    }
    if (file_btn_.contains(x, y) && pick_file) {
        if (auto f = pick_file()) {
            source_input_.SetText(f->string());
        }
        return true;
    }
    if (folder_btn_.contains(x, y) && pick_folder) {
        if (auto d = pick_folder()) {
            source_input_.SetText(d->string());
        }
        return true;
    }
    if (piece_btn_.contains(x, y)) {
        BlurAll();
        dropdown_.id = 1;
        dropdown_.selected_index = piece_size_idx_;
        dropdown_.options.clear();
        for (const auto& c : kPieceChoices) {
            dropdown_.options.emplace_back(c.label);
        }
        LayoutDropdownPopup(
            dropdown_,
            UiRect{piece_btn_.left(), piece_btn_.top(), piece_btn_.width(), piece_btn_.height()},
            win_w_, win_h_, 24.0F, piece_btn_.width());
        return true;
    }
    if (format_btn_.contains(x, y)) {
        BlurAll();
        dropdown_.id = 2;
        dropdown_.selected_index =
            version_ == TorrentVersion::Hybrid ? 0U : (version_ == TorrentVersion::V2 ? 1U : 2U);
        dropdown_.options = {"Hybrid (v1 + v2)", "v2 only", "v1 only"};
        LayoutDropdownPopup(dropdown_,
                            UiRect{format_btn_.left(), format_btn_.top(), format_btn_.width(),
                                   format_btn_.height()},
                            win_w_, win_h_, 24.0F, format_btn_.width());
        return true;
    }
    if (private_box_.contains(x, y)) {
        is_private_ = !is_private_;
        return true;
    }
    if (seed_box_.contains(x, y)) {
        start_seeding_ = !start_seeding_;
        return true;
    }
    if (ok_btn_.contains(x, y)) {
        if (source_input_.text.empty()) {
            std::scoped_lock lock(result_mutex_);
            error_text_ = "Select a source file or folder";
            return true;
        }
        const std::filesystem::path src(source_input_.text);
        std::error_code ec;
        if (!std::filesystem::exists(src, ec)) {
            std::scoped_lock lock(result_mutex_);
            error_text_ = "Source path does not exist";
            return true;
        }
        std::wstring def_name = src.filename().wstring();
        if (def_name.empty()) {
            def_name = L"torrent";
        }
        def_name += L".torrent";
        if (!pick_save_torrent) {
            return true;
        }
        auto out = pick_save_torrent(def_name);
        if (!out) {
            return true;
        }
        StartBuild(std::move(*out));
        return true;
    }
    return true;
}

void CreateTorrentDialog::StartBuild(std::filesystem::path out_path) {
    CancelBuild();
    TorrentCreateOptions opts;
    opts.source_path = std::filesystem::path(source_input_.text);
    opts.tracker_tiers = ParseTrackersText(trackers_input_.text);
    for (const auto& tier : ParseTrackersText(webseeds_input_.text)) {
        for (const auto& ws : tier) {
            if (ws.starts_with("http://") || ws.starts_with("https://")) {
                opts.web_seeds.push_back(ws);
            }
        }
    }
    opts.piece_length = kPieceChoices[piece_size_idx_].bytes;
    opts.version = version_;
    opts.is_private = is_private_;
    opts.comment = comment_input_.text;

    const bool seed_now = start_seeding_;
    std::error_code ec;
    const bool is_dir = std::filesystem::is_directory(opts.source_path, ec);
    const std::filesystem::path seed_dir =
        is_dir ? opts.source_path.parent_path() : opts.source_path.parent_path();

    {
        std::scoped_lock lock(result_mutex_);
        error_text_.clear();
        submission_.reset();
    }
    progress_.store(0.0F);
    building_.store(true);

    worker_ = std::jthread([this, opts = std::move(opts), out_path = std::move(out_path), seed_dir,
                            seed_now](std::stop_token st) mutable {
        auto built = CreateTorrentBytes(
            opts,
            [this](std::uint64_t done, std::uint64_t total) {
                if (total > 0U) {
                    progress_.store(static_cast<float>(done) / static_cast<float>(total));
                }
                if (wake_cb_) {
                    wake_cb_();
                }
            },
            st);
        if (st.stop_requested()) {
            building_.store(false);
            return;
        }
        if (!built) {
            {
                std::scoped_lock lock(result_mutex_);
                error_text_ = built.error().message;
            }
            building_.store(false);
            if (wake_cb_) {
                wake_cb_();
            }
            return;
        }

        std::ofstream fout(out_path, std::ios::binary | std::ios::trunc);
        if (!fout) {
            {
                std::scoped_lock lock(result_mutex_);
                error_text_ = "Failed to write .torrent file";
            }
            building_.store(false);
            if (wake_cb_) {
                wake_cb_();
            }
            return;
        }
        fout.write(reinterpret_cast<const char*>(built->data()),
                   static_cast<std::streamsize>(built->size()));
        fout.close();

        {
            std::scoped_lock lock(result_mutex_);
            submission_ = CreateTorrentSubmission{.torrent_bytes = std::move(*built),
                                                  .output_torrent_path = std::move(out_path),
                                                  .source_save_dir = seed_dir,
                                                  .start_seeding = seed_now};
        }
        building_.store(false);
        open_ = false;
        if (wake_cb_) {
            wake_cb_();
        }
    });
}

bool CreateTorrentDialog::OnKeyDown(std::uint32_t vk, bool ctrl, bool shift,
                                    const std::function<std::string()>& get_clipboard) {
    if (!open_) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
            return true;
        }
        Close();
        return true;
    }
    if (building_.load()) {
        return true;
    }
    if (vk == VK_TAB) {
        std::array<TextInputState*, 4> fields{&source_input_, &trackers_input_, &webseeds_input_,
                                              &comment_input_};
        std::size_t cur = 0;
        bool found = false;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (fields[i]->focused) {
                cur = i;
                found = true;
            }
            fields[i]->Blur();
        }
        const std::size_t next = !found ? 0
                                        : (shift ? (cur + fields.size() - 1U) % fields.size()
                                                 : (cur + 1U) % fields.size());
        fields[next]->Focus(true);
        return true;
    }
    TextInputState* active = FocusedInput();
    if (active == nullptr) {
        return true;
    }
    if (ctrl && vk == 'V' && get_clipboard) {
        active->InsertText(get_clipboard());
    } else if (ctrl && vk == 'A') {
        active->SelectAll();
    } else if (vk == VK_BACK) {
        active->Backspace();
    } else if (vk == VK_DELETE) {
        active->DeleteForward();
    } else if (vk == VK_LEFT) {
        active->MoveLeft(shift);
    } else if (vk == VK_RIGHT) {
        active->MoveRight(shift);
    } else if (vk == VK_HOME) {
        active->MoveHome(shift);
    } else if (vk == VK_END) {
        active->MoveEnd(shift);
    }
    return true;
}

bool CreateTorrentDialog::OnChar(std::uint32_t codepoint) {
    if (!open_ || building_.load()) {
        return false;
    }
    if (TextInputState* active = FocusedInput(); active != nullptr) {
        active->InsertChar(codepoint);
    }
    return true;
}

bool CreateTorrentDialog::StepAnimation(float dt_sec, bool animations_enabled) noexcept {
    bool active = false;
    active |= private_anim_.Step(dt_sec, animations_enabled);
    active |= seed_anim_.Step(dt_sec, animations_enabled);
    return active;
}

bool CreateTorrentDialog::IsAnimating() const noexcept {
    return private_anim_.IsActive() || seed_anim_.IsActive();
}

std::optional<CreateTorrentSubmission> CreateTorrentDialog::TakeSubmission() {
    std::scoped_lock lock(result_mutex_);
    auto out = std::move(submission_);
    submission_.reset();
    return out;
}

TextInputState* CreateTorrentDialog::FocusedInput() noexcept {
    if (source_input_.focused) {
        return &source_input_;
    }
    if (trackers_input_.focused) {
        return &trackers_input_;
    }
    if (webseeds_input_.focused) {
        return &webseeds_input_;
    }
    if (comment_input_.focused) {
        return &comment_input_;
    }
    return nullptr;
}

} // namespace harbour
