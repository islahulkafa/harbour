use std::fmt::Write as _;

use crate::error::{Error, Result};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MagnetFileRange {
    pub first: usize,
    pub last: usize,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MagnetUri {
    pub info_hash: [u8; 20],
    pub info_hash_v1: Option<[u8; 20]>,
    pub info_hash_v2: Option<[u8; 32]>,
    pub display_name: Vec<u8>,
    pub trackers: Vec<Vec<u8>>,
    pub peer_hints: Vec<Vec<u8>>,
    pub web_seeds: Vec<Vec<u8>>,
    pub select_only: Vec<MagnetFileRange>,
}

fn hex_nibble(b: u8) -> Option<u8> {
    match b {
        b'0'..=b'9' => Some(b - b'0'),
        b'a'..=b'f' => Some(10 + b - b'a'),
        b'A'..=b'F' => Some(10 + b - b'A'),
        _ => None,
    }
}

fn url_decode(input: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(input.len());
    let mut i = 0;
    while i < input.len() {
        if input[i] == b'%'
            && i + 2 < input.len()
            && let (Some(hi), Some(lo)) = (hex_nibble(input[i + 1]), hex_nibble(input[i + 2]))
        {
            out.push((hi << 4) | lo);
            i += 3;
            continue;
        }
        if input[i] == b'+' {
            out.push(b' ');
        } else {
            out.push(input[i]);
        }
        i += 1;
    }
    out
}

fn url_encode_upper(input: &[u8]) -> String {
    let mut out = String::with_capacity(input.len() * 2);
    for &c in input {
        let unreserved = c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_' | b'.' | b'~');
        if unreserved {
            out.push(c as char);
        } else {
            let _ = write!(out, "%{c:02X}");
        }
    }
    out
}

pub fn decode_hex_20(hex: &[u8]) -> Result<[u8; 20]> {
    if hex.len() != 40 {
        return Err(Error::parse("Invalid hex info_hash length"));
    }
    let mut out = [0u8; 20];
    for (i, slot) in out.iter_mut().enumerate() {
        let hi =
            hex_nibble(hex[i * 2]).ok_or_else(|| Error::parse("Invalid hex digit in info_hash"))?;
        let lo = hex_nibble(hex[i * 2 + 1])
            .ok_or_else(|| Error::parse("Invalid hex digit in info_hash"))?;
        *slot = (hi << 4) | lo;
    }
    Ok(out)
}

pub fn decode_hex_32(hex: &[u8]) -> Result<[u8; 32]> {
    if hex.len() != 64 {
        return Err(Error::parse("Invalid SHA-256 hex length"));
    }
    let mut out = [0u8; 32];
    for (i, slot) in out.iter_mut().enumerate() {
        let hi = hex_nibble(hex[i * 2]).ok_or_else(|| Error::parse("Invalid hex digit in btmh"))?;
        let lo =
            hex_nibble(hex[i * 2 + 1]).ok_or_else(|| Error::parse("Invalid hex digit in btmh"))?;
        *slot = (hi << 4) | lo;
    }
    Ok(out)
}

pub fn decode_base32_20(b32: &[u8]) -> Result<[u8; 20]> {
    if b32.len() != 32 {
        return Err(Error::parse("Invalid Base32 info_hash length"));
    }
    let mut out = [0u8; 20];
    let mut buffer = 0u32;
    let mut bits_left = 0i32;
    let mut out_idx = 0usize;
    for &raw in b32 {
        let c = raw.to_ascii_uppercase();
        let val = match c {
            b'A'..=b'Z' => (c - b'A') as u32,
            b'2'..=b'7' => (26 + c - b'2') as u32,
            _ => return Err(Error::parse("Invalid Base32 character in info_hash")),
        };
        buffer = (buffer << 5) | val;
        bits_left += 5;
        if bits_left >= 8 {
            bits_left -= 8;
            out[out_idx] = ((buffer >> bits_left) & 0xFF) as u8;
            out_idx += 1;
        }
    }
    if out_idx != 20 {
        return Err(Error::parse("Decoded Base32 info_hash length mismatch"));
    }
    Ok(out)
}

pub fn parse_magnet_uri(uri: &[u8]) -> Result<MagnetUri> {
    let Some(mut query) = uri.strip_prefix(b"magnet:?") else {
        return Err(Error::parse("URI does not start with magnet:?"));
    };

    let mut info_hash_v1: Option<[u8; 20]> = None;
    let mut info_hash_v2: Option<[u8; 32]> = None;
    let mut display_name = Vec::new();
    let mut trackers = Vec::new();
    let mut peer_hints = Vec::new();
    let mut web_seeds: Vec<Vec<u8>> = Vec::new();
    let mut select_only: Vec<MagnetFileRange> = Vec::new();
    let mut has_xt = false;

    while !query.is_empty() {
        let (pair, rest) = match query.iter().position(|&b| b == b'&') {
            Some(pos) => (&query[..pos], &query[pos + 1..]),
            None => (query, &[][..]),
        };
        query = rest;

        let Some(eq) = pair.iter().position(|&b| b == b'=') else {
            continue;
        };
        let key = &pair[..eq];
        let val = &pair[eq + 1..];

        match key {
            b"xt" => {
                let decoded = url_decode(val);
                if let Some(hash_part) = decoded.strip_prefix(b"urn:btih:") {
                    let parsed = if hash_part.len() == 40 {
                        decode_hex_20(hash_part)?
                    } else if hash_part.len() == 32 {
                        decode_base32_20(hash_part)?
                    } else {
                        return Err(Error::parse("Unsupported btih"));
                    };
                    info_hash_v1 = Some(parsed);
                    has_xt = true;
                } else if let Some(hash_part) = decoded.strip_prefix(b"urn:btmh:1220") {
                    let parsed = decode_hex_32(hash_part)?;
                    info_hash_v2 = Some(parsed);
                    has_xt = true;
                }
            }
            b"dn" => {
                display_name = url_decode(val);
            }
            b"tr" => {
                let tr = url_decode(val);
                if !tr.is_empty() {
                    trackers.push(tr);
                }
            }
            b"x.pe" => {
                let pe = url_decode(val);
                if !pe.is_empty() {
                    peer_hints.push(pe);
                }
            }
            b"ws" => {
                let ws = url_decode(val);
                if (ws.starts_with(b"http://") || ws.starts_with(b"https://"))
                    && !web_seeds.contains(&ws)
                {
                    web_seeds.push(ws);
                }
            }
            b"so" => {
                let decoded = url_decode(val);
                if let Ok(text) = std::str::from_utf8(&decoded) {
                    for tok in text.split(',') {
                        if select_only.len() >= 4096 {
                            break;
                        }
                        if tok.is_empty() {
                            continue;
                        }
                        if let Some((a_s, b_s)) = tok.split_once('-') {
                            if let (Ok(a), Ok(b)) = (a_s.parse::<usize>(), b_s.parse::<usize>())
                                && a <= b
                            {
                                select_only.push(MagnetFileRange { first: a, last: b });
                            }
                        } else if let Ok(idx) = tok.parse::<usize>() {
                            select_only.push(MagnetFileRange {
                                first: idx,
                                last: idx,
                            });
                        }
                    }
                }
            }
            _ => {}
        }
    }

    if !select_only.is_empty() {
        select_only.sort_by_key(|r| (r.first, r.last));
        let mut merged: Vec<MagnetFileRange> = Vec::with_capacity(select_only.len());
        for r in select_only {
            if let Some(last) = merged.last_mut()
                && r.first <= last.last.saturating_add(1)
            {
                last.last = last.last.max(r.last);
            } else {
                merged.push(r);
            }
        }
        select_only = merged;
    }

    if !has_xt {
        return Err(Error::parse(
            "Magnet URI missing valid xt=urn:btih or xt=urn:btmh",
        ));
    }

    let info_hash = match (info_hash_v1, info_hash_v2) {
        (Some(v1), _) => v1,
        (None, Some(v2)) => {
            let mut h = [0u8; 20];
            h.copy_from_slice(&v2[..20]);
            h
        }
        (None, None) => unreachable!(),
    };

    Ok(MagnetUri {
        info_hash,
        info_hash_v1,
        info_hash_v2,
        display_name,
        trackers,
        peer_hints,
        web_seeds,
        select_only,
    })
}

pub fn format_magnet_uri(
    v1_hash: Option<&[u8; 20]>,
    v2_hash: Option<&[u8; 32]>,
    display_name: &[u8],
    trackers: &[&[u8]],
    select_only: &[MagnetFileRange],
) -> String {
    let mut out = String::with_capacity(96 + display_name.len() * 2);
    out.push_str("magnet:?");
    let mut need_amp = false;

    let push_sep = |s: &mut String, amp: &mut bool| {
        if *amp {
            s.push('&');
        }
        *amp = true;
    };

    if let Some(v1) = v1_hash {
        push_sep(&mut out, &mut need_amp);
        out.push_str("xt=urn:btih:");
        for b in v1 {
            let _ = write!(out, "{b:02x}");
        }
    }
    if let Some(v2) = v2_hash {
        push_sep(&mut out, &mut need_amp);
        out.push_str("xt=urn:btmh:1220");
        for b in v2 {
            let _ = write!(out, "{b:02x}");
        }
    }
    if !display_name.is_empty() {
        push_sep(&mut out, &mut need_amp);
        out.push_str("dn=");
        out.push_str(&url_encode_upper(display_name));
    }
    for tr in trackers {
        if !tr.is_empty() {
            push_sep(&mut out, &mut need_amp);
            out.push_str("tr=");
            out.push_str(&url_encode_upper(tr));
        }
    }
    if !select_only.is_empty() {
        push_sep(&mut out, &mut need_amp);
        out.push_str("so=");
        for (i, r) in select_only.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            let _ = write!(out, "{}", r.first);
            if r.last > r.first {
                let _ = write!(out, "-{}", r.last);
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_and_formats_hybrid_and_select_only() {
        let v1 = [0xAB; 20];
        let v2 = [0xCD; 32];
        let ranges = [
            MagnetFileRange { first: 0, last: 2 },
            MagnetFileRange { first: 5, last: 5 },
        ];
        let uri = format_magnet_uri(
            Some(&v1),
            Some(&v2),
            b"Test File",
            &[b"https://tracker.example/announce"],
            &ranges,
        );
        let parsed = parse_magnet_uri(uri.as_bytes()).unwrap();
        assert_eq!(parsed.info_hash_v1, Some(v1));
        assert_eq!(parsed.info_hash_v2, Some(v2));
        assert_eq!(parsed.display_name, b"Test File");
        assert_eq!(
            parsed.trackers,
            vec![b"https://tracker.example/announce".to_vec()]
        );
        assert_eq!(parsed.select_only, ranges);
    }

    #[test]
    fn parses_base32_btih() {
        let uri = b"magnet:?xt=urn:btih:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
        let parsed = parse_magnet_uri(uri).unwrap();
        assert_eq!(parsed.info_hash, [0u8; 20]);
    }
}
