use std::cmp::Ordering;
use std::iter::Peekable;

use serde_json::Value;

use crate::{Error, Result};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SemVer<'a> {
    pub major: u32,
    pub minor: u32,
    pub patch: u32,
    pub prerelease: &'a [u8],
}

fn trim_ws(mut bytes: &[u8]) -> &[u8] {
    while matches!(bytes.first(), Some(b' ' | b'\t' | b'\r' | b'\n')) {
        bytes = &bytes[1..];
    }
    while matches!(bytes.last(), Some(b' ' | b'\t' | b'\r' | b'\n')) {
        bytes = &bytes[..bytes.len() - 1];
    }
    bytes
}

pub fn parse_semver(text: &[u8]) -> Option<SemVer<'_>> {
    let text = trim_ws(text);
    let text = match text {
        [b'v' | b'V', rest @ ..] => rest,
        _ => text,
    };
    let text = text.split(|&byte| byte == b'+').next()?;
    let mut tag = text.splitn(2, |&byte| byte == b'-');
    let mut parts = tag.next()?.split(|&byte| byte == b'.');
    let parse_part = |part: &[u8]| {
        if part.first().is_some_and(u8::is_ascii_digit) {
            str::from_utf8(part).ok()?.parse::<u32>().ok()
        } else {
            None
        }
    };
    let major = parse_part(parts.next()?)?;
    let minor = parse_part(parts.next()?)?;
    let patch = parse_part(parts.next()?)?;
    if parts.next().is_some() {
        return None;
    }
    Some(SemVer {
        major,
        minor,
        patch,
        prerelease: tag.next().unwrap_or_default(),
    })
}

pub fn compare_semver(a: &SemVer<'_>, b: &SemVer<'_>) -> Ordering {
    (
        a.major,
        a.minor,
        a.patch,
        a.prerelease.is_empty(),
        a.prerelease,
    )
        .cmp(&(
            b.major,
            b.minor,
            b.patch,
            b.prerelease.is_empty(),
            b.prerelease,
        ))
}

pub fn is_update_available(current: &[u8], latest_tag: &[u8]) -> bool {
    match (parse_semver(current), parse_semver(latest_tag)) {
        (Some(current), Some(latest)) => compare_semver(&latest, &current).is_gt(),
        _ => false,
    }
}

#[derive(Debug, Default, PartialEq, Eq)]
pub struct GitHubReleaseInfo {
    pub tag_name: String,
    pub version: String,
    pub name: String,
    pub html_url: String,
    pub body: String,
    pub installer_url: String,
    pub portable_url: String,
    pub draft: bool,
    pub prerelease: bool,
}

pub fn parse_github_release_json(
    json: &[u8],
    default_releases_url: &str,
) -> Result<GitHubReleaseInfo> {
    let value = serde_json::from_slice::<Value>(json)
        .map_err(|error| Error::parse(format!("Malformed GitHub release JSON: {error}")))?;
    let Value::Object(mut release) = value else {
        return Err(Error::parse("Release JSON must be an object"));
    };
    let mut take_string = |key| match release.remove(key) {
        Some(Value::String(text)) => text,
        _ => String::new(),
    };
    let tag_name = take_string("tag_name");
    if tag_name.is_empty() {
        return Err(Error::parse("Release JSON missing tag_name"));
    }

    let version = match parse_semver(tag_name.as_bytes()) {
        Some(tag) => {
            let mut version = format!("{}.{}.{}", tag.major, tag.minor, tag.patch);
            if !tag.prerelease.is_empty() {
                version.push('-');
                // The prerelease is a slice of the JSON string at ASCII boundaries.
                version.push_str(&String::from_utf8_lossy(tag.prerelease));
            }
            version
        }
        None => tag_name.clone(),
    };
    let mut html_url = take_string("html_url");
    if html_url.is_empty() {
        html_url.push_str(default_releases_url);
    }
    let mut info = GitHubReleaseInfo {
        tag_name,
        version,
        name: take_string("name"),
        html_url,
        body: take_string("body"),
        draft: matches!(release.get("draft"), Some(Value::Bool(true))),
        prerelease: matches!(release.get("prerelease"), Some(Value::Bool(true))),
        ..GitHubReleaseInfo::default()
    };
    if let Some(Value::Array(assets)) = release.remove("assets") {
        for asset in assets {
            let Value::Object(mut asset) = asset else {
                return Err(Error::parse("Invalid asset object"));
            };
            let Some(Value::String(url)) = asset.remove("browser_download_url") else {
                continue;
            };
            if url.is_empty() {
                continue;
            }
            let name = asset
                .get("name")
                .and_then(Value::as_str)
                .unwrap_or_default();
            if info.installer_url.is_empty() && name.ends_with("-win64-setup.exe") {
                info.installer_url = url;
            } else if info.portable_url.is_empty() && name.ends_with("-win64-portable.zip") {
                info.portable_url = url;
            }
        }
    }
    Ok(info)
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MarkdownSpanStyle {
    Normal,
    Bold,
    Code,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MarkdownBlockKind {
    Heading1,
    Heading2,
    Heading3,
    Bullet,
    Paragraph,
    Blank,
}

#[derive(Debug, PartialEq, Eq)]
pub struct MarkdownSpan {
    pub text: Vec<u8>,
    pub style: MarkdownSpanStyle,
}

#[derive(Debug, PartialEq, Eq)]
pub struct MarkdownBlock {
    pub kind: MarkdownBlockKind,
    pub spans: Vec<MarkdownSpan>,
}

fn append_span(spans: &mut Vec<MarkdownSpan>, text: &[u8], style: MarkdownSpanStyle) {
    if text.is_empty() {
        return;
    }
    if let Some(last) = spans.last_mut().filter(|span| span.style == style) {
        last.text.extend_from_slice(text);
    } else {
        spans.push(MarkdownSpan {
            text: text.to_vec(),
            style,
        });
    }
}

fn delimiters<'a>(
    line: &'a [u8],
    token: &'static [u8],
) -> Peekable<impl Iterator<Item = usize> + 'a> {
    line.windows(token.len())
        .enumerate()
        .filter_map(move |(index, bytes)| (bytes == token).then_some(index))
        .peekable()
}

fn next_delimiter(
    delimiters: &mut Peekable<impl Iterator<Item = usize>>,
    from: usize,
) -> Option<usize> {
    while delimiters.next_if(|&index| index < from).is_some() {}
    delimiters.peek().copied()
}

fn parse_inline_markdown(line: &[u8]) -> Vec<MarkdownSpan> {
    use MarkdownSpanStyle::{Bold, Code, Normal};

    // Advancing cursors keep repeated unmatched delimiters from rescanning the suffix.
    let mut tick = delimiters(line, b"`");
    let mut star_pair = delimiters(line, b"**");
    let mut bracket = delimiters(line, b"]");
    let mut paren = delimiters(line, b")");
    let mut spans = Vec::new();
    let mut pos = 0;
    let mut plain_start = 0;
    while pos < line.len() {
        let token = match line[pos] {
            b'`' => next_delimiter(&mut tick, pos + 1)
                .filter(|&end| end > pos + 1)
                .map(|end| (pos + 1, end, end + 1, Code)),
            b'*' if line.get(pos + 1) == Some(&b'*') => next_delimiter(&mut star_pair, pos + 2)
                .filter(|&end| end > pos + 2)
                .map(|end| (pos + 2, end, end + 2, Bold)),
            b'[' => next_delimiter(&mut bracket, pos + 1)
                .filter(|&end| line.get(end + 1) == Some(&b'('))
                .and_then(|end| next_delimiter(&mut paren, end + 2).map(|close| (end, close)))
                .map(|(end, close)| (pos + 1, end, close + 1, Normal)),
            _ => None,
        };
        if let Some((start, end, next, style)) = token {
            append_span(&mut spans, &line[plain_start..pos], Normal);
            append_span(&mut spans, &line[start..end], style);
            pos = next;
            plain_start = next;
        } else {
            pos += 1;
        }
    }
    append_span(&mut spans, &line[plain_start..], Normal);
    spans
}

pub fn parse_release_notes_markdown(markdown: &[u8]) -> Vec<MarkdownBlock> {
    use MarkdownBlockKind::{Blank, Bullet, Heading1, Heading2, Heading3, Paragraph};

    let mut blocks: Vec<MarkdownBlock> = Vec::new();
    for line in markdown.split(|&byte| byte == b'\n').map(trim_ws) {
        if line.is_empty() {
            if blocks.last().is_some_and(|block| block.kind != Blank) {
                blocks.push(MarkdownBlock {
                    kind: Blank,
                    spans: Vec::new(),
                });
            }
            continue;
        }
        let (kind, text) = match line {
            [b'#', b' ', text @ ..] => (Heading1, text),
            [b'#', b'#', b' ', text @ ..] => (Heading2, text),
            [b'#', b'#', b'#', b' ', text @ ..] => (Heading3, text),
            [b'-' | b'*', b' ', text @ ..] => (Bullet, text),
            _ => (Paragraph, line),
        };
        blocks.push(MarkdownBlock {
            kind,
            spans: parse_inline_markdown(trim_ws(text)),
        });
    }
    if blocks.last().is_some_and(|block| block.kind == Blank) {
        blocks.pop();
    }
    blocks
}
