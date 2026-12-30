use std::borrow::Cow;
use std::collections::BTreeMap;

use crate::inflate::{inflate_gzip, inflate_raw, inflate_zlib};
use crate::{Error, Result};

#[derive(Debug, PartialEq, Eq)]
pub struct HttpResponse {
    pub status_code: i32,
    pub headers: BTreeMap<Vec<u8>, Vec<u8>>,
    pub body: Vec<u8>,
}

fn find(bytes: &[u8], needle: &[u8]) -> Option<usize> {
    bytes.windows(needle.len()).position(|part| part == needle)
}

fn trim_value(bytes: &[u8]) -> &[u8] {
    bytes.trim_ascii_matches(b" \t", b" \t\r")
}

trait TrimBytes {
    fn trim_ascii_matches(&self, leading: &[u8], trailing: &[u8]) -> &[u8];
}

impl TrimBytes for [u8] {
    fn trim_ascii_matches(&self, leading: &[u8], trailing: &[u8]) -> &[u8] {
        let mut bytes = self;
        while let Some((_, rest)) = bytes.split_first().filter(|(b, _)| leading.contains(b)) {
            bytes = rest;
        }
        while let Some((_, rest)) = bytes.split_last().filter(|(b, _)| trailing.contains(b)) {
            bytes = rest;
        }
        bytes
    }
}

fn unsigned_decimal<T: std::str::FromStr>(bytes: &[u8]) -> Option<T> {
    if !bytes.iter().all(u8::is_ascii_digit) {
        return None;
    }
    std::str::from_utf8(bytes).ok()?.parse().ok()
}

fn body_limit_error() -> Error {
    Error::out_of_range("HTTP response body exceeds maximum allowed bytes")
}

fn decode_chunked(mut raw: &[u8], limit: usize) -> Result<Vec<u8>> {
    let mut out = Vec::new();
    while !raw.is_empty() {
        let end = find(raw, b"\r\n").ok_or_else(|| Error::parse("Malformed HTTP chunk header"))?;
        let size = raw[..end].split(|&b| b == b';').next().unwrap_or_default();
        let len = std::str::from_utf8(size)
            .ok()
            .filter(|s| s.bytes().all(|b| b.is_ascii_hexdigit()))
            .and_then(|s| usize::from_str_radix(s, 16).ok())
            .ok_or_else(|| Error::parse("Invalid HTTP chunk size"))?;
        raw = &raw[end + 2..];
        if len == 0 {
            break;
        }
        let (chunk, rest) = raw
            .split_at_checked(len)
            .ok_or_else(|| Error::parse("Truncated HTTP chunk payload"))?;
        if len > limit - out.len() {
            return Err(body_limit_error());
        }
        out.extend_from_slice(chunk);
        raw = rest.strip_prefix(b"\r\n").unwrap_or(rest);
    }
    Ok(out)
}

pub fn parse_http_response(raw: &[u8], max_body_bytes: usize) -> Result<HttpResponse> {
    let header_end = find(raw, b"\r\n\r\n")
        .ok_or_else(|| Error::parse("HTTP response missing header terminator"))?;
    let header = &raw[..header_end];
    let (status, mut lines) = match find(header, b"\r\n") {
        Some(end) => (&header[..end], &header[end + 2..]),
        None => (header, &[][..]),
    };
    let space = status
        .iter()
        .position(|&b| b == b' ')
        .ok_or_else(|| Error::parse("Malformed HTTP status line"))?;
    let code = status[space + 1..].trim_ascii_matches(b" ", b"");
    let code = code
        .get(..3)
        .ok_or_else(|| Error::parse("Missing HTTP status code"))?;
    let status_code = std::str::from_utf8(code)
        .ok()
        .filter(|s| !s.starts_with('+'))
        .and_then(|s| s.parse::<i32>().ok())
        .ok_or_else(|| Error::parse("Invalid HTTP status code"))?;

    let mut headers = BTreeMap::new();
    while !lines.is_empty() {
        let (line, rest) = match find(lines, b"\r\n") {
            Some(end) => (&lines[..end], &lines[end + 2..]),
            None => (lines, &[][..]),
        };
        lines = rest;
        if let Some(colon) = line.iter().position(|&b| b == b':') {
            headers.insert(
                trim_value(&line[..colon]).to_ascii_lowercase(),
                trim_value(&line[colon + 1..]).to_vec(),
            );
        }
    }

    let raw_body = &raw[header_end + 4..];
    let body: Cow<'_, [u8]> = if headers
        .get(b"transfer-encoding".as_slice())
        .is_some_and(|value| {
            value
                .windows(7)
                .any(|word| word.eq_ignore_ascii_case(b"chunked"))
        }) {
        Cow::Owned(decode_chunked(raw_body, max_body_bytes)?)
    } else {
        let raw_body = if let Some(value) = headers.get(b"content-length".as_slice()) {
            let len = unsigned_decimal::<usize>(value)
                .ok_or_else(|| Error::parse("Invalid Content-Length header"))?;
            &raw_body[..len.min(raw_body.len())]
        } else {
            raw_body
        };
        if raw_body.len() > max_body_bytes {
            return Err(body_limit_error());
        }
        Cow::Borrowed(raw_body)
    };
    let encoding = headers
        .get(b"content-encoding".as_slice())
        .map_or(b"".as_slice(), |s| trim_value(s));
    let body = if encoding.eq_ignore_ascii_case(b"gzip") || encoding.eq_ignore_ascii_case(b"x-gzip")
    {
        inflate_gzip(&body, max_body_bytes)?
    } else if encoding.eq_ignore_ascii_case(b"deflate") {
        inflate_zlib(&body, max_body_bytes).or_else(|_| inflate_raw(&body, max_body_bytes))?
    } else {
        body.into_owned()
    };
    Ok(HttpResponse {
        status_code,
        headers,
        body,
    })
}

pub fn parse_retry_after_seconds(bytes: &[u8]) -> Option<u32> {
    unsigned_decimal(bytes.trim_ascii_matches(b" \t", b" \t"))
}
