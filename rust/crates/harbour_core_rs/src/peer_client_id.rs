const UNKNOWN: &[u8] = b"Unknown";
const MAX_CLIENT_VERSION_BYTES: usize = 64;

fn sanitize_client_string(raw: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(raw.len().min(MAX_CLIENT_VERSION_BYTES));
    for &byte in raw {
        if byte < b' ' || byte == 0x7f {
            continue;
        }
        if out.len() == MAX_CLIENT_VERSION_BYTES {
            break;
        }
        if byte != b' ' || out.last().is_some_and(|last| *last != b' ') {
            out.push(byte);
        }
    }
    if out.last() == Some(&b' ') {
        out.pop();
    }
    out
}

fn base62_digit(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'A'..=b'Z' => Some(byte - b'A' + 10),
        b'a'..=b'z' => Some(byte - b'a' + 36),
        _ => None,
    }
}

fn azureus_name(code: &[u8]) -> Option<&'static str> {
    Some(match code {
        b"qB" => "qBittorrent",
        b"TR" => "Transmission",
        b"DE" => "Deluge",
        b"UT" => "uTorrent",
        b"UM" => "uTorrent Mac",
        b"UE" => "uTorrent Web",
        b"BT" => "BitTorrent",
        b"LT" => "libtorrent",
        b"lt" => "rTorrent",
        b"HB" => "Harbour",
        b"BC" => "BitComet",
        b"AZ" => "BiglyBT",
        b"KT" => "KTorrent",
        b"AR" => "Aria2",
        b"FD" => "Free Download Manager",
        b"PI" => "PicoTorrent",
        b"TI" => "Tixati",
        b"WW" => "WebTorrent",
        b"XL" => "Xunlei",
        b"XF" => "Xfplay",
        b"WT" => "BitLet",
        b"PB" => "PB",
        b"SD" => "Thunder",
        b"HL" => "Halite",
        b"KG" => "KGet",
        _ => return None,
    })
}

fn azureus_display_name(name: &str, version: &[u8]) -> Vec<u8> {
    let mut out = name.to_owned();
    for (index, digit) in version.iter().copied().map_while(base62_digit).enumerate() {
        if index == 3 && digit == 0 {
            break;
        }
        out.push(if index == 0 { ' ' } else { '.' });
        out.push_str(&digit.to_string());
    }
    out.into_bytes()
}

fn shadow_display_name(id: &[u8; 20]) -> Option<Vec<u8>> {
    if &id[4..7] != b"---" {
        return None;
    }
    let name = match id[0] {
        b'S' => "Shadow's",
        b'T' => "BitTornado",
        b'U' => "UPnP NAT BitTorrent",
        b'A' => "ABC",
        b'O' => "Osprey Permaseed",
        _ => return None,
    };
    let major = base62_digit(id[1])?;
    let minor = base62_digit(id[2])?;
    let patch = base62_digit(id[3])?;
    Some(format!("{name} {major}.{minor}.{patch}").into_bytes())
}

pub fn decode_peer_client_name(peer_id: &[u8; 20], ext_client_version: &[u8]) -> Vec<u8> {
    let extension_name = sanitize_client_string(ext_client_version);
    if !extension_name.is_empty() {
        return extension_name;
    }

    if peer_id[0] == b'-' && peer_id[7] == b'-' {
        if let Some(name) = azureus_name(&peer_id[1..3]) {
            return azureus_display_name(name, &peer_id[3..7]);
        }
        let fallback = sanitize_client_string(&peer_id[1..7]);
        return if fallback.is_empty() {
            UNKNOWN.to_vec()
        } else {
            fallback
        };
    }

    if let [b'M', major, b'-', minor, b'-', patch, b'-', b'-'] = peer_id[..8]
        && major.is_ascii_digit()
        && minor.is_ascii_digit()
        && patch.is_ascii_digit()
    {
        return format!(
            "Mainline {}.{}.{}",
            char::from(major),
            char::from(minor),
            char::from(patch)
        )
        .into_bytes();
    }

    shadow_display_name(peer_id).unwrap_or_else(|| UNKNOWN.to_vec())
}
