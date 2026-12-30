#include "ui/layout/update_checker.hpp"

#include <cstddef>
#include <utility>

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

[[nodiscard]] HarbourSemVer BorrowSemVer(const SemVer& version) noexcept {
    const auto prerelease = ffi::FfiByteView(version.prerelease);
    // The comparison entry point only reads this borrowed buffer.
    return {version.major,
            version.minor,
            version.patch,
            {const_cast<std::uint8_t*>(prerelease.data), prerelease.len, 0}};
}

} // namespace

std::optional<SemVer> ParseSemVer(std::string_view text) {
    ffi::ScopedSemVer result;
    bool found = false;
    if (harbour_rs_semver_parse(ffi::FfiByteView(text), &found, &result.raw) != HARBOUR_FFI_OK ||
        !found) {
        return std::nullopt;
    }
    const auto& raw = result.raw;
    return SemVer{raw.major, raw.minor, raw.patch, ffi::FfiBytesToString(raw.prerelease)};
}

int CompareSemVer(const SemVer& a, const SemVer& b) noexcept {
    const auto lhs = BorrowSemVer(a);
    const auto rhs = BorrowSemVer(b);
    return harbour_rs_semver_compare(&lhs, &rhs);
}

bool IsUpdateAvailable(std::string_view current_version, std::string_view latest_tag) {
    return harbour_rs_semver_is_update_available(ffi::FfiByteView(current_version),
                                                 ffi::FfiByteView(latest_tag));
}

Result<GitHubReleaseInfo> ParseGitHubReleaseJson(std::string_view json) {
    ffi::ScopedGitHubReleaseInfo result;
    ffi::ScopedFfiBytes error;
    const auto status = harbour_rs_github_release_parse(
        ffi::FfiByteView(json), ffi::FfiByteView(kGitHubReleasesPageUrl), &result.raw, &error.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, error);
    }
    const auto& raw = result.raw;
    return GitHubReleaseInfo{ffi::FfiBytesToString(raw.tag_name),
                             ffi::FfiBytesToString(raw.version),
                             ffi::FfiBytesToString(raw.name),
                             ffi::FfiBytesToString(raw.html_url),
                             ffi::FfiBytesToString(raw.body),
                             ffi::FfiBytesToString(raw.installer_url),
                             ffi::FfiBytesToString(raw.portable_url),
                             raw.draft,
                             raw.prerelease};
}

std::vector<MarkdownBlock> ParseReleaseNotesMarkdown(std::string_view markdown) {
    ffi::ScopedMarkdownBlockList result;
    if (harbour_rs_release_notes_parse(ffi::FfiByteView(markdown), &result.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    std::vector<MarkdownBlock> blocks;
    blocks.reserve(result.raw.len);
    for (std::size_t i = 0; i < result.raw.len; ++i) {
        const auto& raw = result.raw.items[i];
        MarkdownBlock block{static_cast<MarkdownBlockKind>(raw.kind), {}};
        block.spans.reserve(raw.len);
        for (std::size_t j = 0; j < raw.len; ++j) {
            const auto& span = raw.spans[j];
            block.spans.push_back(
                {ffi::FfiBytesToString(span.text), static_cast<MarkdownSpanStyle>(span.style)});
        }
        blocks.push_back(std::move(block));
    }
    return blocks;
}

} // namespace harbour
