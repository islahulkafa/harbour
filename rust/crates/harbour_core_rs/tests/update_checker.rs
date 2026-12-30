use std::cmp::Ordering;

use harbour_core_rs::ErrorCode;
use harbour_core_rs::update_checker::{
    MarkdownBlockKind as Kind, MarkdownSpanStyle as Style, SemVer, compare_semver,
    is_update_available, parse_github_release_json, parse_release_notes_markdown, parse_semver,
};

const DEFAULT_URL: &str = "https://example.invalid/releases";

#[test]
fn semver_normalizes_prefix_and_build_without_requiring_utf8_prerelease() {
    assert_eq!(
        parse_semver(b" \r\nV001.2.4294967295-alpha\xff+build\t"),
        Some(SemVer {
            major: 1,
            minor: 2,
            patch: u32::MAX,
            prerelease: b"alpha\xff",
        })
    );
    assert_eq!(parse_semver(b"v1.2.3-").unwrap().prerelease, b"");
}

#[test]
fn semver_rejects_invalid_numeric_components() {
    for invalid in [
        b"".as_slice(),
        b"v",
        b"1.2",
        b"1.2.3.4",
        b"1..3",
        b"1.+2.3",
        b"1.-2.3",
        b"1. 2.3",
        b"1.2.4294967296",
        b"1.2.\xff",
    ] {
        assert_eq!(parse_semver(invalid), None, "{invalid:?}");
    }
}

#[test]
fn semver_sorts_numeric_components_then_prereleases_lexicographically() {
    for (a, b, expected) in [
        ("2.0.0", "1.9.9", Ordering::Greater),
        ("1.2.0", "1.1.9", Ordering::Greater),
        ("1.1.0", "1.1.1", Ordering::Less),
        ("1.1.1", "1.1.1-rc", Ordering::Greater),
        ("1.1.1-2", "1.1.1-10", Ordering::Greater),
        ("1.1.1", "1.1.1+meta", Ordering::Equal),
    ] {
        assert_eq!(
            compare_semver(
                &parse_semver(a.as_bytes()).unwrap(),
                &parse_semver(b.as_bytes()).unwrap()
            ),
            expected
        );
    }
    assert!(is_update_available(b"1.1.1-rc", b"v1.1.1"));
    assert!(!is_update_available(b"1.1.1", b"v1.1.1+meta"));
    assert!(!is_update_available(b"1.1.1", b"invalid"));
    assert!(!is_update_available(b"invalid", b"1.1.1"));
}

#[test]
fn release_json_decodes_surrogate_pairs_and_normalizes_the_tag() {
    let release = parse_github_release_json(
        br#"{"tag_name":"v01.2.3-rc+build","body":"\uD83D\uDE80","name":"Title","draft":true,"prerelease":true, "html_url":"https://example.invalid/tag"}"#,
        DEFAULT_URL,
    )
    .unwrap();
    assert_eq!(release.tag_name, "v01.2.3-rc+build");
    assert_eq!(release.version, "1.2.3-rc");
    assert_eq!(release.body, "\u{1f680}");
    assert_eq!(release.name, "Title");
    assert_eq!(release.html_url, "https://example.invalid/tag");
    assert!(release.draft);
    assert!(release.prerelease);
}

#[test]
fn release_json_selects_first_nonempty_urls_by_asset_name() {
    let release = parse_github_release_json(
        br#"{"tag_name":"nightly","html_url":"","name":3,"body":false,"draft":{},"prerelease":"true","unknown":[0,{}],"assets":[
                {"name":null,"browser_download_url":"not-an-asset-win64-setup.exe"},
                {"name":"first-win64-setup.exe","browser_download_url":4},
                {"name":"second-win64-setup.exe","browser_download_url":""},
                {"name":"third-win64-setup.exe","browser_download_url":"https://example.invalid/setup?id=1"},
                {"name":"fourth-win64-setup.exe","browser_download_url":"https://example.invalid/setup?id=2"},
                {"name":"first-win64-portable.zip","browser_download_url":"https://example.invalid/portable?id=3"},
                {"name":"second-win64-portable.zip","browser_download_url":"https://example.invalid/portable?id=4"}
            ]}"#,
        DEFAULT_URL,
    )
    .unwrap();
    assert_eq!(release.version, "nightly");
    assert_eq!(release.html_url, DEFAULT_URL);
    assert_eq!(release.name, "");
    assert_eq!(release.body, "");
    assert!(!release.draft);
    assert!(!release.prerelease);
    assert_eq!(release.installer_url, "https://example.invalid/setup?id=1");
    assert_eq!(
        release.portable_url,
        "https://example.invalid/portable?id=3"
    );
}

#[test]
fn release_json_ignores_non_array_assets() {
    let release =
        parse_github_release_json(br#"{"tag_name":"1.2.3","assets":{}}"#, DEFAULT_URL).unwrap();
    assert_eq!(release.html_url, DEFAULT_URL);
    assert_eq!(release.installer_url, "");
    assert_eq!(release.portable_url, "");
}

#[test]
fn release_json_rejects_invalid_documents() {
    for invalid in [
        br#"[]"#.as_slice(),
        br#"{}"#,
        br#"{"tag_name":""}"#,
        br#"{"tag_name":17}"#,
        br#"{"tag_name":"v1.2.3"} junk"#,
        br#"{"tag_name":"v1.2.3","number":1.}"#,
        br#"{"tag_name":"v1.2.3","body":"\uD83D"}"#,
        b"{\"tag_name\":\"\xff\"}",
        br#"{"tag_name":"v1.2.3","assets":[{},null]}"#,
    ] {
        let error = parse_github_release_json(invalid, DEFAULT_URL).unwrap_err();
        assert_eq!(error.code, ErrorCode::ParseError, "{invalid:?}");
    }
}

#[test]
fn markdown_trims_lines_and_collapses_only_internal_blank_blocks() {
    let blocks = parse_release_notes_markdown(
        b" \r\n # One\r\n## Two\n### Three\n\n \t\n- A\n* B\nPlain\n\n",
    );
    let kinds: Vec<_> = blocks.iter().map(|block| block.kind).collect();
    assert_eq!(
        kinds,
        [
            Kind::Heading1,
            Kind::Heading2,
            Kind::Heading3,
            Kind::Blank,
            Kind::Bullet,
            Kind::Bullet,
            Kind::Paragraph,
        ]
    );
    let lines: Vec<_> = blocks
        .iter()
        .map(|block| block.spans.first().map(|span| span.text.as_slice()))
        .collect();
    assert_eq!(
        lines,
        [
            Some(b"One".as_slice()),
            Some(b"Two"),
            Some(b"Three"),
            None,
            Some(b"A"),
            Some(b"B"),
            Some(b"Plain"),
        ]
    );
}

#[test]
fn markdown_preserves_bytes_and_coalesces_adjacent_styles() {
    let blocks =
        parse_release_notes_markdown(b"a\xff[label](url)b**first****second**`1``2`[broken](url\n");
    let spans: Vec<_> = blocks[0]
        .spans
        .iter()
        .map(|span| (span.text.as_slice(), span.style))
        .collect();
    assert_eq!(
        spans,
        [
            (b"a\xfflabelb".as_slice(), Style::Normal),
            (b"firstsecond", Style::Bold),
            (b"12", Style::Code),
            (b"[broken](url", Style::Normal),
        ]
    );
}

#[test]
fn markdown_keeps_unclosed_inline_delimiters_literal() {
    let blocks = parse_release_notes_markdown(b"prefix `unclosed **bold [label");
    assert_eq!(blocks[0].spans.len(), 1);
    assert_eq!(blocks[0].spans[0].style, Style::Normal);
    assert_eq!(blocks[0].spans[0].text, b"prefix `unclosed **bold [label");
}
