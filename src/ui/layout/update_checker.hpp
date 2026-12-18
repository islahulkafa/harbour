#pragma once

#include "crypto/error.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace harbour {

inline constexpr std::string_view kGitHubLatestReleaseApiUrl =
    "https://api.github.com/repos/islahulkafa/harbour/releases/latest";
inline constexpr std::string_view kGitHubReleasesPageUrl =
    "https://github.com/islahulkafa/harbour/releases";

struct SemVer {
    std::uint32_t major{0};
    std::uint32_t minor{0};
    std::uint32_t patch{0};
    std::string prerelease;

    [[nodiscard]] bool operator==(const SemVer&) const = default;
};

struct GitHubReleaseInfo {
    std::string tag_name;
    std::string version;
    std::string name;
    std::string html_url;
    std::string body;
    std::string installer_url;
    std::string portable_url;
    bool draft{false};
    bool prerelease{false};
};

[[nodiscard]] std::optional<SemVer> ParseSemVer(std::string_view text);
[[nodiscard]] int CompareSemVer(const SemVer& a, const SemVer& b) noexcept;
[[nodiscard]] bool IsUpdateAvailable(std::string_view current_version, std::string_view latest_tag);
[[nodiscard]] Result<GitHubReleaseInfo> ParseGitHubReleaseJson(std::string_view json);

enum class MarkdownSpanStyle : std::uint8_t { Normal, Bold, Code };

struct MarkdownSpan {
    std::string text;
    MarkdownSpanStyle style{MarkdownSpanStyle::Normal};

    [[nodiscard]] bool operator==(const MarkdownSpan&) const = default;
};

enum class MarkdownBlockKind : std::uint8_t {
    Heading1,
    Heading2,
    Heading3,
    Bullet,
    Paragraph,
    Blank
};

struct MarkdownBlock {
    MarkdownBlockKind kind{MarkdownBlockKind::Paragraph};
    std::vector<MarkdownSpan> spans;

    [[nodiscard]] bool operator==(const MarkdownBlock&) const = default;
};

[[nodiscard]] std::vector<MarkdownBlock> ParseReleaseNotesMarkdown(std::string_view markdown);

} // namespace harbour
