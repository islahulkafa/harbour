use std::fmt::Write as _;

use crate::error::{Error, Result};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ParsedUrl {
    pub scheme: String,
    pub host: String,
    pub port: u16,
    pub path_and_query: String,
}

fn is_unreserved(c: u8) -> bool {
    c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_' | b'.' | b'~')
}

pub fn parse_url(url: &str) -> Result<ParsedUrl> {
    let Some(scheme_pos) = url.find("://") else {
        return Err(Error::parse("URL missing scheme"));
    };
    if scheme_pos == 0 {
        return Err(Error::parse("URL missing scheme"));
    }
    let scheme = url[..scheme_pos].to_ascii_lowercase();
    let rest = &url[scheme_pos + 3..];

    let (authority, path_and_query) = match rest.find('/') {
        Some(pos) => (&rest[..pos], rest[pos..].to_string()),
        None => (rest, "/".to_string()),
    };
    if authority.is_empty() {
        return Err(Error::parse("URL missing authority"));
    }

    let hostport = match authority.rfind('@') {
        Some(pos) => &authority[pos + 1..],
        None => authority,
    };

    let (host, port_str) = if let Some(after_bracket) = hostport.strip_prefix('[') {
        let Some(close) = after_bracket.find(']') else {
            return Err(Error::parse("Malformed IPv6 host in URL"));
        };
        let h = &after_bracket[..close];
        let rem = &after_bracket[close + 1..];
        let p = if rem.is_empty() {
            ""
        } else if let Some(port_part) = rem.strip_prefix(':') {
            port_part
        } else {
            return Err(Error::parse("Invalid port delimiter after IPv6 host"));
        };
        (h.to_string(), p)
    } else if let Some(colon) = hostport.rfind(':') {
        (hostport[..colon].to_string(), &hostport[colon + 1..])
    } else {
        (hostport.to_string(), "")
    };

    if host.is_empty() {
        return Err(Error::parse("URL host is empty"));
    }

    let port = if !port_str.is_empty() {
        let p = port_str
            .parse::<u16>()
            .map_err(|_| Error::parse("Invalid port in URL"))?;
        if p == 0 {
            return Err(Error::parse("Invalid port in URL"));
        }
        p
    } else {
        match scheme.as_str() {
            "http" => 80,
            "https" => 443,
            "udp" => 6969,
            _ => return Err(Error::parse("Unsupported URL scheme without port")),
        }
    };

    Ok(ParsedUrl {
        scheme,
        host,
        port,
        path_and_query,
    })
}

pub fn resolve_url_reference(base: &str, reference: &str) -> String {
    let reference = match reference.find('#') {
        Some(pos) => &reference[..pos],
        None => reference,
    };
    let base = match base.find(['?', '#']) {
        Some(pos) => &base[..pos],
        None => base,
    };
    if let Some(scheme_end) = reference.find(':') {
        let delim = reference.find(['/', '?']).unwrap_or(reference.len());
        if scheme_end < delim {
            return reference.to_string();
        }
    }
    let Some(authority) = base.find("://") else {
        return reference.to_string();
    };
    if reference.starts_with("//") {
        return format!("{}{}", &base[..authority + 1], reference);
    }
    let path_pos = base[authority + 3..].find('/').map(|p| p + authority + 3);
    let origin = match path_pos {
        Some(p) => &base[..p],
        None => base,
    };
    if reference.starts_with('/') {
        return format!("{origin}{reference}");
    }
    if reference.is_empty() || reference.starts_with('?') {
        let sep = if path_pos.is_none() { "/" } else { "" };
        return format!("{base}{sep}{reference}");
    }
    let directory = match path_pos {
        Some(_) => &base[..base.rfind('/').unwrap_or(0)],
        None => base,
    };
    format!("{directory}/{reference}")
}

pub fn percent_encode(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len() * 3);
    for &b in bytes {
        if is_unreserved(b) {
            out.push(b as char);
        } else {
            let _ = write!(out, "%{b:02x}");
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_ipv4_ipv6_and_defaults() {
        let u = parse_url("HTTPS://[2001:db8::1]/announce?a=1").unwrap();
        assert_eq!(u.scheme, "https");
        assert_eq!(u.host, "2001:db8::1");
        assert_eq!(u.port, 443);
        assert_eq!(u.path_and_query, "/announce?a=1");

        let udp = parse_url("udp://tracker.example").unwrap();
        assert_eq!(udp.port, 6969);
        assert_eq!(udp.path_and_query, "/");
    }

    #[test]
    fn resolves_references_and_encodes() {
        assert_eq!(
            resolve_url_reference("https://example.com/a/b", "c"),
            "https://example.com/a/c"
        );
        assert_eq!(percent_encode(b"a b~c"), "a%20b~c");
    }
}
