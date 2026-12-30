use std::ops::Range;

use crate::{Error, Result, peer_codec::IpAddr};

#[derive(Debug, PartialEq, Eq)]
pub enum Socks5Addr {
    Ip(IpAddr),
    /// Byte range in the caller's original packet, not necessarily UTF-8.
    Domain(Range<usize>),
}

#[derive(Debug, PartialEq, Eq)]
pub struct Socks5Packet {
    pub addr: Socks5Addr,
    pub port: u16,
    pub consumed: usize,
    pub reply: u8,
}

impl Socks5Packet {
    pub fn check_udp_associate_reply(&self) -> Result<()> {
        check_reply("UDP associate", self.reply)
    }
}

pub fn encode_socks5_greeting(user_pass: bool) -> Vec<u8> {
    if user_pass {
        vec![5, 2, 0, 2]
    } else {
        vec![5, 1, 0]
    }
}

pub fn parse_socks5_method_selection(data: &[u8]) -> Result<Option<u8>> {
    match data {
        [5, 255, ..] => Err(Error::permission_denied(
            "SOCKS5 proxy rejected all auth methods",
        )),
        [5, method, ..] => Ok(Some(*method)),
        [_, _, ..] => Err(Error::protocol("Invalid SOCKS5 version in greeting reply")),
        _ => Ok(None),
    }
}

pub fn encode_socks5_user_pass_auth(user: &[u8], pass: &[u8]) -> Result<Vec<u8>> {
    let (Ok(user_len), Ok(pass_len)) = (u8::try_from(user.len()), u8::try_from(pass.len())) else {
        return Err(Error::invalid_argument(
            "SOCKS5 credentials exceed 255 bytes",
        ));
    };
    let mut out = vec![1, user_len];
    out.extend_from_slice(user);
    out.push(pass_len);
    out.extend_from_slice(pass);
    Ok(out)
}

pub fn parse_socks5_user_pass_reply(data: &[u8]) -> Result<bool> {
    match data {
        [1, 0, ..] => Ok(true),
        [1, _, ..] => Err(Error::permission_denied(
            "SOCKS5 username/password authentication failed",
        )),
        [_, _, ..] => Err(Error::protocol("Invalid SOCKS5 auth reply version")),
        _ => Ok(false),
    }
}

fn append_ip(out: &mut Vec<u8>, ip: IpAddr) {
    let (tag, address): (u8, &[u8]) = match &ip {
        IpAddr::V4(bytes) => (1, bytes),
        IpAddr::V6(bytes) => (4, bytes),
    };
    out.push(tag);
    out.extend_from_slice(address);
}

fn encode_socks5_request(
    command: u8,
    host: &[u8],
    port: u16,
    ip: Option<IpAddr>,
) -> Result<Vec<u8>> {
    let mut out = vec![5, command, 0];
    if let Some(ip) = ip {
        append_ip(&mut out, ip);
    } else {
        let len = u8::try_from(host.len()).map_err(|_| {
            Error::invalid_argument(if command == 1 {
                "SOCKS5 target hostname exceeds 255 bytes"
            } else {
                "SOCKS5 UDP associate host exceeds 255 bytes"
            })
        })?;
        out.extend_from_slice(&[3, len]);
        out.extend_from_slice(host);
    }
    out.extend_from_slice(&port.to_be_bytes());
    Ok(out)
}

// The caller supplies the platform's literal classification (or None to force a domain).
pub fn encode_socks5_connect_request(
    host: &[u8],
    port: u16,
    ip: Option<IpAddr>,
) -> Result<Vec<u8>> {
    if host.is_empty() || port == 0 {
        return Err(Error::invalid_argument(
            "Invalid SOCKS5 target host or port",
        ));
    }
    encode_socks5_request(1, host, port, ip)
}

pub fn encode_socks5_udp_associate_request(
    host: &[u8],
    port: u16,
    ip: Option<IpAddr>,
) -> Result<Vec<u8>> {
    if host.is_empty() {
        return Err(Error::invalid_argument(
            "SOCKS5 UDP associate client host is empty",
        ));
    }
    encode_socks5_request(3, host, port, ip)
}

fn check_reply(command: &str, reply: u8) -> Result<()> {
    let reason = match reply {
        0 => return Ok(()),
        1 => "General SOCKS server failure",
        2 => "Connection not allowed by ruleset",
        3 => "Network unreachable",
        4 => "Host unreachable",
        5 => "Connection refused",
        6 => "TTL expired",
        7 => "Command not supported",
        8 => "Address type not supported",
        _ => "Unknown SOCKS5 error",
    };
    Err(Error::network(format!("SOCKS5 {command} failed: {reason}")))
}

fn parse_address(data: &[u8], invalid_atyp: &str) -> Result<Option<Socks5Packet>> {
    let Some(&tag) = data.get(3) else {
        return Ok(None);
    };
    let (start, len) = match tag {
        1 => (4, 4),
        4 => (4, 16),
        3 => {
            let Some(&len) = data.get(4) else {
                return Ok(None);
            };
            (5, usize::from(len))
        }
        _ => return Err(Error::protocol(invalid_atyp)),
    };
    let range = start..start + len;
    let end = range.end;
    let Some(port) = data.get(end..end + 2).and_then(|x| x.try_into().ok()) else {
        return Ok(None);
    };
    let addr = match tag {
        1 => Socks5Addr::Ip(IpAddr::V4(
            data[range].try_into().expect("IPv4 address size"),
        )),
        4 => Socks5Addr::Ip(IpAddr::V6(
            data[range].try_into().expect("IPv6 address size"),
        )),
        _ => Socks5Addr::Domain(range),
    };
    Ok(Some(Socks5Packet {
        addr,
        port: u16::from_be_bytes(port),
        consumed: end + 2,
        reply: data[1],
    }))
}

pub fn parse_socks5_connect_reply(data: &[u8], consumed: &mut usize) -> Result<bool> {
    *consumed = 0;
    if data.len() < 4 {
        return Ok(false);
    }
    if data[0] != 5 {
        return Err(Error::protocol("Invalid SOCKS5 version in connect reply"));
    }
    let Some(packet) = parse_address(data, "Unsupported SOCKS5 reply ATYP")? else {
        return Ok(false);
    };
    *consumed = packet.consumed;
    check_reply("connect", packet.reply)?;
    Ok(true)
}

/// Reply status is checked separately so callers can retain legacy resolution/error ordering.
pub fn parse_socks5_udp_associate_reply(data: &[u8]) -> Result<Option<Socks5Packet>> {
    if data.len() < 4 {
        return Ok(None);
    }
    if data[0] != 5 {
        return Err(Error::protocol(
            "Invalid SOCKS5 version in UDP associate reply",
        ));
    }
    parse_address(data, "Unsupported SOCKS5 address type")
}

pub fn encode_socks5_udp_datagram(ip: IpAddr, port: u16, payload: &[u8]) -> Result<Vec<u8>> {
    if port == 0 {
        return Err(Error::invalid_argument("SOCKS5 UDP target port is 0"));
    }
    let mut out = vec![0, 0, 0];
    append_ip(&mut out, ip);
    out.extend_from_slice(&port.to_be_bytes());
    out.extend_from_slice(payload);
    Ok(out)
}

pub fn parse_socks5_udp_datagram(data: &[u8]) -> Result<Socks5Packet> {
    let [rsv0, rsv1, frag, _, ..] = data else {
        return Err(Error::protocol("SOCKS5 UDP datagram truncated"));
    };
    if *rsv0 != 0 || *rsv1 != 0 {
        return Err(Error::protocol("Invalid SOCKS5 UDP datagram RSV bytes"));
    }
    if *frag != 0 {
        return Err(Error::protocol(
            "Fragmented SOCKS5 UDP datagrams unsupported",
        ));
    }
    parse_address(data, "Unsupported SOCKS5 address type")?
        .ok_or_else(|| Error::protocol("SOCKS5 UDP datagram header truncated"))
}

pub fn base64_encode(data: &[u8]) -> Vec<u8> {
    const ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = Vec::new();
    for chunk in data.chunks(3) {
        let a = chunk[0];
        let b = chunk.get(1).copied().unwrap_or(0);
        let c = chunk.get(2).copied().unwrap_or(0);
        out.push(ALPHABET[usize::from(a >> 2)]);
        out.push(ALPHABET[usize::from(((a & 3) << 4) | (b >> 4))]);
        out.push(if chunk.len() > 1 {
            ALPHABET[usize::from(((b & 15) << 2) | (c >> 6))]
        } else {
            b'='
        });
        out.push(if chunk.len() > 2 {
            ALPHABET[usize::from(c & 63)]
        } else {
            b'='
        });
    }
    out
}

pub fn encode_http_connect_request(
    host: &[u8],
    port: u16,
    user: &[u8],
    pass: &[u8],
) -> Result<Vec<u8>> {
    if host.is_empty() || port == 0 {
        return Err(Error::invalid_argument(
            "HTTP CONNECT target host/port invalid",
        ));
    }
    if [host, user, pass]
        .into_iter()
        .flatten()
        .any(|b| matches!(b, b'\r' | b'\n'))
    {
        return Err(Error::invalid_argument(
            "HTTP CONNECT header contains CR/LF",
        ));
    }
    let mut authority = Vec::new();
    if host.contains(&b':') && host[0] != b'[' {
        authority.push(b'[');
        authority.extend_from_slice(host);
        authority.push(b']');
    } else {
        authority.extend_from_slice(host);
    }
    authority.push(b':');
    authority.extend_from_slice(port.to_string().as_bytes());
    let mut request = [
        b"CONNECT ".as_slice(),
        &authority,
        b" HTTP/1.1\r\nHost: ",
        &authority,
        b"\r\n",
    ]
    .concat();
    if !user.is_empty() || !pass.is_empty() {
        let credentials = [user, b":", pass].concat();
        request.extend_from_slice(b"Proxy-Authorization: Basic ");
        request.extend_from_slice(&base64_encode(&credentials));
        request.extend_from_slice(b"\r\n");
    }
    request.extend_from_slice(b"\r\n");
    Ok(request)
}

pub fn parse_http_connect_response(data: &[u8]) -> Result<Option<usize>> {
    let Some(end) = data.windows(4).position(|w| w == b"\r\n\r\n") else {
        return if data.len() > 16_384 {
            Err(Error::protocol("HTTP CONNECT response headers too large"))
        } else {
            Ok(None)
        };
    };
    let line_end = data[..=end + 1]
        .windows(2)
        .position(|w| w == b"\r\n")
        .unwrap_or(end);
    let line = &data[..line_end];
    if !line.starts_with(b"HTTP/1.") {
        return Err(Error::protocol("Invalid HTTP CONNECT status line"));
    }
    let Some(space) = line.iter().position(|&b| b == b' ') else {
        return Err(Error::protocol("Malformed HTTP CONNECT status line"));
    };
    let mut code = &line[space + 1..];
    while let Some(rest) = code.strip_prefix(b" ") {
        code = rest;
    }
    let sign = usize::from(code.starts_with(b"-"));
    let len = sign
        + code[sign..]
            .iter()
            .take_while(|b| b.is_ascii_digit())
            .count();
    let status: i32 = std::str::from_utf8(&code[..len])
        .ok()
        .and_then(|s| s.parse().ok())
        .ok_or_else(|| Error::protocol("Invalid HTTP CONNECT status code"))?;
    match status {
        200..=299 => Ok(Some(end + 4)),
        407 => Err(Error::permission_denied(
            "HTTP proxy authentication required (407)",
        )),
        _ => Err(Error::network(format!(
            "HTTP CONNECT failed with status {status}"
        ))),
    }
}
