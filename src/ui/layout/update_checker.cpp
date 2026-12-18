#include "ui/layout/update_checker.hpp"

#include <charconv>
#include <cstddef>
#include <string>

namespace harbour {

namespace {

[[nodiscard]] std::string_view TrimWs(std::string_view s) noexcept {
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1U);
    }
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1U);
    }
    return s;
}

class JsonCursor {
public:
    explicit JsonCursor(std::string_view input) noexcept : s_(input) {}

    void SkipWs() noexcept {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    [[nodiscard]] bool Eof() const noexcept { return pos_ >= s_.size(); }
    [[nodiscard]] char Peek() const noexcept { return pos_ < s_.size() ? s_[pos_] : '\0'; }

    bool Consume(char expected) noexcept {
        SkipWs();
        if (pos_ < s_.size() && s_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    [[nodiscard]] std::optional<std::string> ParseString() {
        SkipWs();
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            return std::nullopt;
        }
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') {
                return out;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= s_.size()) {
                return std::nullopt;
            }
            const char esc = s_[pos_++];
            switch (esc) {
            case '"':
                out.push_back('"');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '/':
                out.push_back('/');
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                if (pos_ + 4U > s_.size()) {
                    return std::nullopt;
                }
                std::uint32_t cp = 0U;
                const auto [ptr, ec] =
                    std::from_chars(s_.data() + pos_, s_.data() + pos_ + 4U, cp, 16);
                if (ec != std::errc{} || ptr != s_.data() + pos_ + 4U) {
                    return std::nullopt;
                }
                pos_ += 4U;
                if (cp < 0x80U) {
                    out.push_back(static_cast<char>(cp));
                } else if (cp < 0x800U) {
                    out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
                    out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
                } else {
                    out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
                    out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
                    out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
                }
                break;
            }
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<bool> ParseBool() noexcept {
        SkipWs();
        if (s_.substr(pos_).starts_with("true")) {
            pos_ += 4U;
            return true;
        }
        if (s_.substr(pos_).starts_with("false")) {
            pos_ += 5U;
            return false;
        }
        return std::nullopt;
    }

    bool SkipValue(int depth = 0) {
        if (depth > 32) {
            return false;
        }
        SkipWs();
        if (Eof()) {
            return false;
        }
        const char c = Peek();
        if (c == '"') {
            return ParseString().has_value();
        }
        if (c == '{') {
            ++pos_;
            SkipWs();
            if (Consume('}')) {
                return true;
            }
            while (!Eof()) {
                if (!ParseString().has_value() || !Consume(':') || !SkipValue(depth + 1)) {
                    return false;
                }
                if (Consume('}')) {
                    return true;
                }
                if (!Consume(',')) {
                    return false;
                }
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            SkipWs();
            if (Consume(']')) {
                return true;
            }
            while (!Eof()) {
                if (!SkipValue(depth + 1)) {
                    return false;
                }
                if (Consume(']')) {
                    return true;
                }
                if (!Consume(',')) {
                    return false;
                }
            }
            return false;
        }
        if (s_.substr(pos_).starts_with("true")) {
            pos_ += 4U;
            return true;
        }
        if (s_.substr(pos_).starts_with("false")) {
            pos_ += 5U;
            return true;
        }
        if (s_.substr(pos_).starts_with("null")) {
            pos_ += 4U;
            return true;
        }
        const std::size_t start = pos_;
        if (s_[pos_] == '-') {
            ++pos_;
        }
        while (pos_ < s_.size() &&
               ((s_[pos_] >= '0' && s_[pos_] <= '9') || s_[pos_] == '.' || s_[pos_] == 'e' ||
                s_[pos_] == 'E' || s_[pos_] == '+' || s_[pos_] == '-')) {
            ++pos_;
        }
        return pos_ > start;
    }

private:
    std::string_view s_;
    std::size_t pos_{0U};
};

bool ParseAssetObject(JsonCursor& cur, GitHubReleaseInfo& out) {
    if (!cur.Consume('{')) {
        return false;
    }
    cur.SkipWs();
    if (cur.Consume('}')) {
        return true;
    }
    std::string asset_name;
    std::string download_url;
    while (!cur.Eof()) {
        auto key = cur.ParseString();
        if (!key.has_value() || !cur.Consume(':')) {
            return false;
        }
        if (*key == "name") {
            auto v = cur.ParseString();
            if (v.has_value()) {
                asset_name = std::move(*v);
            } else if (!cur.SkipValue()) {
                return false;
            }
        } else if (*key == "browser_download_url") {
            auto v = cur.ParseString();
            if (v.has_value()) {
                download_url = std::move(*v);
            } else if (!cur.SkipValue()) {
                return false;
            }
        } else if (!cur.SkipValue()) {
            return false;
        }
        if (cur.Consume('}')) {
            break;
        }
        if (!cur.Consume(',')) {
            return false;
        }
    }
    if (!download_url.empty()) {
        if (out.installer_url.empty() && asset_name.ends_with("-win64-setup.exe")) {
            out.installer_url = download_url;
        } else if (out.portable_url.empty() && asset_name.ends_with("-win64-portable.zip")) {
            out.portable_url = download_url;
        }
    }
    return true;
}

} // namespace

std::optional<SemVer> ParseSemVer(std::string_view text) {
    text = TrimWs(text);
    if (text.empty()) {
        return std::nullopt;
    }
    if (text.front() == 'v' || text.front() == 'V') {
        text.remove_prefix(1U);
    }
    if (const std::size_t plus = text.find('+'); plus != std::string_view::npos) {
        text = text.substr(0U, plus);
    }
    std::string_view prerelease;
    if (const std::size_t dash = text.find('-'); dash != std::string_view::npos) {
        prerelease = text.substr(dash + 1U);
        text = text.substr(0U, dash);
    }
    const std::size_t d1 = text.find('.');
    if (d1 == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t d2 = text.find('.', d1 + 1U);
    if (d2 == std::string_view::npos || text.find('.', d2 + 1U) != std::string_view::npos) {
        return std::nullopt;
    }

    auto parse_u32 = [](std::string_view part) -> std::optional<std::uint32_t> {
        if (part.empty()) {
            return std::nullopt;
        }
        std::uint32_t v = 0U;
        const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), v);
        if (ec != std::errc{} || ptr != part.data() + part.size()) {
            return std::nullopt;
        }
        return v;
    };

    const auto maj = parse_u32(text.substr(0U, d1));
    const auto min = parse_u32(text.substr(d1 + 1U, d2 - d1 - 1U));
    const auto pat = parse_u32(text.substr(d2 + 1U));
    if (!maj || !min || !pat) {
        return std::nullopt;
    }
    return SemVer{*maj, *min, *pat, std::string(prerelease)};
}

int CompareSemVer(const SemVer& a, const SemVer& b) noexcept {
    if (a.major != b.major) {
        return a.major < b.major ? -1 : 1;
    }
    if (a.minor != b.minor) {
        return a.minor < b.minor ? -1 : 1;
    }
    if (a.patch != b.patch) {
        return a.patch < b.patch ? -1 : 1;
    }
    if (a.prerelease.empty() != b.prerelease.empty()) {
        return a.prerelease.empty() ? 1 : -1;
    }
    if (a.prerelease != b.prerelease) {
        return a.prerelease < b.prerelease ? -1 : 1;
    }
    return 0;
}

bool IsUpdateAvailable(std::string_view current_version, std::string_view latest_tag) {
    const auto cur = ParseSemVer(current_version);
    const auto lat = ParseSemVer(latest_tag);
    if (!cur.has_value() || !lat.has_value()) {
        return false;
    }
    return CompareSemVer(*lat, *cur) > 0;
}

Result<GitHubReleaseInfo> ParseGitHubReleaseJson(std::string_view json) {
    JsonCursor cur(json);
    if (!cur.Consume('{')) {
        return MakeError(ErrorCode::ParseError, "Release JSON must be an object");
    }
    GitHubReleaseInfo info;
    cur.SkipWs();
    if (!cur.Consume('}')) {
        while (!cur.Eof()) {
            auto key = cur.ParseString();
            if (!key.has_value() || !cur.Consume(':')) {
                return MakeError(ErrorCode::ParseError, "Malformed GitHub release JSON");
            }
            if (*key == "tag_name") {
                if (auto v = cur.ParseString()) {
                    info.tag_name = std::move(*v);
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid tag_name");
                }
            } else if (*key == "name") {
                if (auto v = cur.ParseString()) {
                    info.name = std::move(*v);
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid release name");
                }
            } else if (*key == "html_url") {
                if (auto v = cur.ParseString()) {
                    info.html_url = std::move(*v);
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid html_url");
                }
            } else if (*key == "body") {
                if (auto v = cur.ParseString()) {
                    info.body = std::move(*v);
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid body");
                }
            } else if (*key == "draft") {
                if (auto b = cur.ParseBool()) {
                    info.draft = *b;
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid draft flag");
                }
            } else if (*key == "prerelease") {
                if (auto b = cur.ParseBool()) {
                    info.prerelease = *b;
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid prerelease flag");
                }
            } else if (*key == "assets") {
                if (cur.Consume('[')) {
                    cur.SkipWs();
                    if (!cur.Consume(']')) {
                        while (!cur.Eof()) {
                            if (!ParseAssetObject(cur, info)) {
                                return MakeError(ErrorCode::ParseError, "Invalid asset object");
                            }
                            if (cur.Consume(']')) {
                                break;
                            }
                            if (!cur.Consume(',')) {
                                return MakeError(ErrorCode::ParseError, "Expected comma in assets");
                            }
                        }
                    }
                } else if (!cur.SkipValue()) {
                    return MakeError(ErrorCode::ParseError, "Invalid assets field");
                }
            } else if (!cur.SkipValue()) {
                return MakeError(ErrorCode::ParseError, "Malformed field value in release JSON");
            }
            if (cur.Consume('}')) {
                break;
            }
            if (!cur.Consume(',')) {
                return MakeError(ErrorCode::ParseError, "Expected comma in release JSON");
            }
        }
    }

    if (info.tag_name.empty()) {
        return MakeError(ErrorCode::ParseError, "Release JSON missing tag_name");
    }
    if (const auto sv = ParseSemVer(info.tag_name)) {
        info.version = std::to_string(sv->major) + "." + std::to_string(sv->minor) + "." +
                       std::to_string(sv->patch);
        if (!sv->prerelease.empty()) {
            info.version += "-" + sv->prerelease;
        }
    } else {
        info.version = info.tag_name;
    }
    if (info.html_url.empty()) {
        info.html_url = std::string(kGitHubReleasesPageUrl);
    }
    return info;
}

namespace {

void AppendSpan(std::vector<MarkdownSpan>& spans, std::string_view text, MarkdownSpanStyle style) {
    if (text.empty()) {
        return;
    }
    if (!spans.empty() && spans.back().style == style) {
        spans.back().text.append(text);
    } else {
        spans.push_back(MarkdownSpan{std::string(text), style});
    }
}

[[nodiscard]] std::vector<MarkdownSpan> ParseInlineMarkdown(std::string_view line) {
    std::vector<MarkdownSpan> spans;
    std::size_t pos = 0U;
    std::size_t plain_start = 0U;

    auto flush_plain = [&](std::size_t end) {
        if (end > plain_start) {
            AppendSpan(spans, line.substr(plain_start, end - plain_start),
                       MarkdownSpanStyle::Normal);
        }
    };

    while (pos < line.size()) {
        if (line[pos] == '`') {
            const std::size_t close = line.find('`', pos + 1U);
            if (close != std::string_view::npos && close > pos + 1U) {
                flush_plain(pos);
                AppendSpan(spans, line.substr(pos + 1U, close - pos - 1U), MarkdownSpanStyle::Code);
                pos = close + 1U;
                plain_start = pos;
                continue;
            }
        }
        if (pos + 1U < line.size() && line[pos] == '*' && line[pos + 1U] == '*') {
            const std::size_t close = line.find("**", pos + 2U);
            if (close != std::string_view::npos && close > pos + 2U) {
                flush_plain(pos);
                AppendSpan(spans, line.substr(pos + 2U, close - pos - 2U), MarkdownSpanStyle::Bold);
                pos = close + 2U;
                plain_start = pos;
                continue;
            }
        }
        if (line[pos] == '[') {
            const std::size_t close_br = line.find(']', pos + 1U);
            if (close_br != std::string_view::npos && close_br + 1U < line.size() &&
                line[close_br + 1U] == '(') {
                const std::size_t close_par = line.find(')', close_br + 2U);
                if (close_par != std::string_view::npos) {
                    flush_plain(pos);
                    AppendSpan(spans, line.substr(pos + 1U, close_br - pos - 1U),
                               MarkdownSpanStyle::Normal);
                    pos = close_par + 1U;
                    plain_start = pos;
                    continue;
                }
            }
        }
        ++pos;
    }
    flush_plain(line.size());
    return spans;
}

} // namespace

std::vector<MarkdownBlock> ParseReleaseNotesMarkdown(std::string_view markdown) {
    std::vector<MarkdownBlock> blocks;
    std::size_t pos = 0U;
    while (pos <= markdown.size()) {
        std::size_t nl = markdown.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = markdown.size();
        }
        std::string_view line = markdown.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1U);
        }
        const std::string_view trimmed = TrimWs(line);
        if (trimmed.empty()) {
            if (!blocks.empty() && blocks.back().kind != MarkdownBlockKind::Blank) {
                blocks.push_back(MarkdownBlock{MarkdownBlockKind::Blank, {}});
            }
        } else if (trimmed.starts_with("### ")) {
            blocks.push_back(MarkdownBlock{MarkdownBlockKind::Heading3,
                                           ParseInlineMarkdown(TrimWs(trimmed.substr(4U)))});
        } else if (trimmed.starts_with("## ")) {
            blocks.push_back(MarkdownBlock{MarkdownBlockKind::Heading2,
                                           ParseInlineMarkdown(TrimWs(trimmed.substr(3U)))});
        } else if (trimmed.starts_with("# ")) {
            blocks.push_back(MarkdownBlock{MarkdownBlockKind::Heading1,
                                           ParseInlineMarkdown(TrimWs(trimmed.substr(2U)))});
        } else if (trimmed.starts_with("- ") || trimmed.starts_with("* ")) {
            blocks.push_back(MarkdownBlock{MarkdownBlockKind::Bullet,
                                           ParseInlineMarkdown(TrimWs(trimmed.substr(2U)))});
        } else {
            blocks.push_back(
                MarkdownBlock{MarkdownBlockKind::Paragraph, ParseInlineMarkdown(trimmed)});
        }

        if (nl == markdown.size()) {
            break;
        }
        pos = nl + 1U;
    }
    while (!blocks.empty() && blocks.back().kind == MarkdownBlockKind::Blank) {
        blocks.pop_back();
    }
    return blocks;
}

} // namespace harbour
