use crate::{
    Error, Result,
    url::{parse_url, resolve_url_reference},
};

pub type InfoHash = [u8; 20];

pub fn build_lsd_announce_packet(
    port: u16,
    hashes: &[InfoHash],
    cookie: &[u8],
    ipv6: bool,
) -> Vec<u8> {
    let host = if ipv6 {
        "[ff15::efc0:988f]:6771"
    } else {
        "239.192.152.143:6771"
    };
    let mut out = format!("BT-SEARCH * HTTP/1.1\r\nHost: {host}\r\nPort: {port}\r\n").into_bytes();
    const HEX: &[u8; 16] = b"0123456789abcdef";
    for hash in hashes {
        out.extend_from_slice(b"Infohash: ");
        for &b in hash {
            out.push(HEX[usize::from(b >> 4)]);
            out.push(HEX[usize::from(b & 15)]);
        }
        out.extend_from_slice(b"\r\n");
    }
    if !cookie.is_empty() {
        out.extend_from_slice(b"cookie: ");
        out.extend_from_slice(cookie);
        out.extend_from_slice(b"\r\n");
    }
    out.extend_from_slice(b"\r\n\r\n");
    out
}

fn take_line(data: &mut &[u8]) -> Option<(usize, bool)> {
    if data.is_empty() {
        return None;
    }
    let end = data.windows(2).position(|w| w == b"\r\n");
    let len = end.unwrap_or(data.len());
    *data = &data[len + 2 * usize::from(end.is_some())..];
    Some((len, end.is_some()))
}

fn header(line: &[u8]) -> Option<(&[u8], &[u8])> {
    let colon = line.iter().position(|&b| b == b':')?;
    Some((&line[..colon], &line[colon + 1..]))
}

fn parse_hex40(value: &[u8]) -> Option<InfoHash> {
    if value.len() != 40 {
        return None;
    }
    let mut result = [0; 20];
    for (pair, out) in value.as_chunks::<2>().0.iter().zip(&mut result) {
        *out = (char::from(pair[0]).to_digit(16)? as u8) << 4
            | char::from(pair[1]).to_digit(16)? as u8;
    }
    Some(result)
}

pub fn parse_lsd_announce_packet(data: &[u8], local_cookie: &[u8]) -> Option<(u16, Vec<InfoHash>)> {
    if !data.starts_with(b"BT-SEARCH * HTTP/1.1") {
        return None;
    }
    let mut remaining = data;
    let mut port = 0;
    let mut cookie = &[][..];
    let mut hashes = Vec::new();
    loop {
        let current = remaining;
        let Some((len, _)) = take_line(&mut remaining) else {
            break;
        };
        let Some((key, mut value)) = header(&current[..len]) else {
            continue;
        };
        while let Some(rest) = value.strip_prefix(b" ") {
            value = rest;
        }
        if key.eq_ignore_ascii_case(b"port") {
            let digits = value.iter().take_while(|b| b.is_ascii_digit()).count();
            if let Some(parsed) = std::str::from_utf8(&value[..digits])
                .ok()
                .and_then(|s| s.parse::<u16>().ok())
            {
                port = parsed;
            }
        } else if key.eq_ignore_ascii_case(b"cookie") {
            cookie = value;
        } else if key.eq_ignore_ascii_case(b"infohash") {
            hashes.extend(parse_hex40(value));
        }
    }
    (port != 0 && !hashes.is_empty() && (local_cookie.is_empty() || cookie != local_cookie))
        .then_some((port, hashes))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct NatPmpMapping {
    pub internal_port: u16,
    pub external_port: u16,
    pub lifetime_sec: u32,
}

pub fn build_natpmp_map_request(
    internal_port: u16,
    external_port: u16,
    lifetime_sec: u32,
    tcp: bool,
) -> [u8; 12] {
    let [i0, i1] = internal_port.to_be_bytes();
    let [e0, e1] = external_port.to_be_bytes();
    let [l0, l1, l2, l3] = lifetime_sec.to_be_bytes();
    [
        0,
        if tcp { 2 } else { 1 },
        0,
        0,
        i0,
        i1,
        e0,
        e1,
        l0,
        l1,
        l2,
        l3,
    ]
}

pub fn parse_natpmp_map_response(data: &[u8]) -> Result<NatPmpMapping> {
    let [_, _, r0, r1, _, _, _, _, i0, i1, e0, e1, l0, l1, l2, l3, ..] = *data else {
        return Err(Error::parse("NAT-PMP response too short"));
    };
    let result_code = u16::from_be_bytes([r0, r1]);
    if result_code != 0 {
        return Err(Error::network(format!("NAT-PMP error {result_code}")));
    }
    Ok(NatPmpMapping {
        internal_port: u16::from_be_bytes([i0, i1]),
        external_port: u16::from_be_bytes([e0, e1]),
        lifetime_sec: u32::from_be_bytes([l0, l1, l2, l3]),
    })
}

pub fn parse_upnp_ssdp_location(mut data: &[u8]) -> Option<&str> {
    loop {
        let current = data;
        let (len, terminated) = take_line(&mut data)?;
        if len == 0 || !terminated {
            return None;
        }
        if let Some((key, value)) = header(&current[..len])
            && key.eq_ignore_ascii_case(b"location")
        {
            let url = std::str::from_utf8(value).ok()?.trim_matches([' ', '\t']);
            return (is_http_url(url)).then_some(url);
        }
    }
}

fn is_http_url(url: &str) -> bool {
    !url.bytes().any(|b| b.is_ascii_control() || b == b' ')
        && parse_url(url).is_ok_and(|u| matches!(u.scheme.as_str(), "http" | "https"))
}

pub fn parse_upnp_control_url(xml: &[u8], desc_url: &str) -> Option<String> {
    parse_control_url(xml, desc_url, false)
}

/// Select a WANIP control URL for the existing fixed WANIPConnection:1 SOAP action.
pub fn parse_upnp_wanip_v1_control_url(xml: &[u8], desc_url: &str) -> Option<String> {
    parse_control_url(xml, desc_url, true)
}

fn parse_control_url(xml: &[u8], desc_url: &str, legacy_wanip: bool) -> Option<String> {
    if !is_http_url(desc_url) {
        return None;
    }
    let doc = roxmltree::Document::parse(std::str::from_utf8(xml).ok()?).ok()?;
    let mut fallback = None;
    for service in doc
        .descendants()
        .filter(|node| node.is_element() && node.tag_name().name() == "service")
    {
        let text = |name| {
            service
                .children()
                .find(|node| node.is_element() && node.tag_name().name() == name)
                .and_then(|node| node.text())
                .map(str::trim)
        };
        let Some(kind) =
            text("serviceType").and_then(|kind| kind.strip_prefix("urn:schemas-upnp-org:service:"))
        else {
            continue;
        };
        let Some((kind, version)) = kind.split_once(':') else {
            continue;
        };
        let Ok(version) = version.parse::<u32>() else {
            continue;
        };
        if version == 0
            || !matches!(kind, "WANIPConnection" | "WANPPPConnection")
            || (legacy_wanip && kind != "WANIPConnection")
        {
            continue;
        }
        let Some(path) = text("controlURL").filter(|path| !path.is_empty()) else {
            continue;
        };
        let url = if legacy_wanip && !path.starts_with("http") {
            // Legacy mapping treats bare paths as origin-relative and never switches hosts
            // for a network-path reference. Keep that routing for actual SOAP requests.
            let (scheme, rest) = desc_url.split_once("://")?;
            let authority = rest.split(['/', '?', '#']).next()?;
            let slash = if path.starts_with('/') { "" } else { "/" };
            format!("{scheme}://{authority}{slash}{path}")
        } else {
            resolve_url_reference(desc_url, path)
        };
        if !is_http_url(&url) {
            continue;
        }
        if kind == "WANIPConnection" && (!legacy_wanip || version == 1) {
            return Some(url);
        }
        fallback.get_or_insert(url);
    }
    fallback
}
