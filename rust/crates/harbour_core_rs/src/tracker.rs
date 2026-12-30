use crate::bencode::{decode_tree, unpack_compact_peers};
use crate::krpc_codec::Endpoint;
use crate::peer_codec::IpAddr;
use crate::url::percent_encode;
use crate::{Error, ErrorCode, Result};

pub type InfoHash = [u8; 20];

#[derive(Clone, Copy, Debug, Default)]
pub enum TrackerEvent {
    #[default]
    None,
    Started,
    Stopped,
    Completed,
}

#[derive(Debug, Default)]
pub struct AnnounceRequest<'a> {
    pub info_hash: InfoHash,
    pub peer_id: [u8; 20],
    pub port: u16,
    pub uploaded: u64,
    pub downloaded: u64,
    pub left: u64,
    pub event: TrackerEvent,
    pub numwant: u32,
    pub ipv6_hint: &'a [u8],
    pub ipv4_hint: &'a [u8],
}

#[derive(Debug, PartialEq, Eq)]
pub struct TrackerResponse {
    pub interval_sec: u32,
    pub min_interval_sec: u32,
    pub seeders: u32,
    pub leechers: u32,
    pub peers: Vec<Endpoint>,
}

impl Default for TrackerResponse {
    fn default() -> Self {
        Self {
            interval_sec: 1800,
            min_interval_sec: 60,
            seeders: 0,
            leechers: 0,
            peers: Vec::new(),
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub struct ScrapeStats {
    pub seeders: u32,
    pub leechers: u32,
    pub completed: u32,
}

fn query_separator(url: &[u8]) -> u8 {
    if url.contains(&b'?') { b'&' } else { b'?' }
}

pub fn build_http_announce_url(base: &[u8], req: &AnnounceRequest<'_>) -> Vec<u8> {
    let mut out = base.to_vec();
    out.push(query_separator(base));
    let query = format!(
        "info_hash={}&peer_id={}&port={}&uploaded={}&downloaded={}&left={}&compact=1&numwant={}",
        percent_encode(&req.info_hash),
        percent_encode(&req.peer_id),
        req.port,
        req.uploaded,
        req.downloaded,
        req.left,
        req.numwant,
    );
    out.extend_from_slice(query.as_bytes());
    out.extend_from_slice(match req.event {
        TrackerEvent::None => b"",
        TrackerEvent::Started => b"&event=started",
        TrackerEvent::Stopped => b"&event=stopped",
        TrackerEvent::Completed => b"&event=completed",
    });
    for (key, hint) in [(b"&ipv6=", req.ipv6_hint), (b"&ipv4=", req.ipv4_hint)] {
        if !hint.is_empty() {
            out.extend_from_slice(key);
            out.extend_from_slice(percent_encode(hint).as_bytes());
        }
    }
    out
}

pub fn derive_http_scrape_url(url: &[u8]) -> Option<Vec<u8>> {
    let auth = url
        .windows(3)
        .position(|w| w == b"://")
        .map_or(0, |i| i + 3);
    let start = auth + url[auth..].iter().position(|&b| b == b'/')?;
    let end = url[start..]
        .iter()
        .position(|b| matches!(b, b'?' | b'#'))
        .map_or(url.len(), |i| start + i);
    let last = start + url[start..end].iter().rposition(|&b| b == b'/')? + 1;
    if &url[last..end] != b"announce" {
        return None;
    }
    let mut out = url[..last].to_vec();
    out.extend_from_slice(b"scrape");
    out.extend_from_slice(&url[end..]);
    Some(out)
}

pub fn build_http_scrape_url(url: &[u8], hash: &InfoHash) -> Option<Vec<u8>> {
    let mut url = derive_http_scrape_url(url)?;
    url.push(query_separator(&url));
    url.extend_from_slice(b"info_hash=");
    url.extend_from_slice(percent_encode(hash).as_bytes());
    Some(url)
}

fn ip_literal(bytes: &[u8]) -> Option<IpAddr> {
    // The WinSock parser receives a NUL-terminated address string.
    let address = bytes.split(|&b| b == 0).next()?;
    match std::str::from_utf8(address)
        .ok()?
        .parse::<std::net::IpAddr>()
        .ok()?
    {
        std::net::IpAddr::V4(ip) => Some(IpAddr::V4(ip.octets())),
        std::net::IpAddr::V6(ip) => Some(IpAddr::V6(ip.octets())),
    }
}

pub fn parse_http_tracker_response(data: &[u8]) -> Result<TrackerResponse> {
    let root = decode_tree(data, 64, false, false)?.root;
    if root.as_dict().is_none() {
        return Err(Error::parse("Tracker response is not a Bencode dictionary"));
    }
    if let Some(reason) = root.get(b"failure reason").and_then(|v| v.as_bytes()) {
        return Err(Error::protocol(format!(
            "Tracker error: {}",
            String::from_utf8_lossy(reason)
        )));
    }
    let field = |key: &[u8], min: i64, default| {
        root.get(key)
            .and_then(|v| v.as_int())
            .map_or(default, |n| n.max(min) as u32)
    };
    let mut peers = Vec::new();
    if let Some(value) = root.get(b"peers") {
        if let Some(raw) = value.as_bytes() {
            peers = unpack_compact_peers(raw, false);
        } else if let Some(list) = value.as_list() {
            peers.extend(list.iter().filter_map(|peer| {
                let ip = ip_literal(peer.get(b"ip")?.as_bytes()?)?;
                let port = u16::try_from(peer.get(b"port")?.as_int()?).ok()?;
                (port != 0).then_some(Endpoint { ip, port })
            }));
        }
    }
    if let Some(raw) = root.get(b"peers6").and_then(|v| v.as_bytes()) {
        peers.extend(unpack_compact_peers(raw, true));
    }
    Ok(TrackerResponse {
        interval_sec: field(b"interval", 1, 1800),
        min_interval_sec: field(b"min interval", 1, 60),
        seeders: field(b"complete", 0, 0),
        leechers: field(b"incomplete", 0, 0),
        peers,
    })
}

pub fn parse_http_scrape_response(data: &[u8], hash: &InfoHash) -> Result<ScrapeStats> {
    let root = decode_tree(data, 64, false, false)?.root;
    if root.as_dict().is_none() {
        return Err(Error::parse("Scrape response is not a Bencode dictionary"));
    }
    if let Some(reason) = root.get(b"failure reason").and_then(|v| v.as_bytes()) {
        return Err(Error::protocol(format!(
            "Tracker scrape error: {}",
            String::from_utf8_lossy(reason)
        )));
    }
    let files = root
        .get(b"files")
        .and_then(|v| v.as_dict())
        .ok_or_else(|| Error::parse("Scrape response missing 'files' dictionary"))?;
    let stats = files
        .get(hash.as_slice())
        .and_then(|v| v.as_dict())
        .ok_or_else(|| Error::not_found("Info hash missing from scrape response"))?;
    let count = |key: &[u8]| stats.get(key).and_then(|v| v.as_int()).unwrap_or(0).max(0) as u32;
    Ok(ScrapeStats {
        seeders: count(b"complete"),
        leechers: count(b"incomplete"),
        completed: count(b"downloaded"),
    })
}

fn read_u32(bytes: &[u8]) -> u32 {
    u32::from_be_bytes(bytes.try_into().expect("four-byte codec field"))
}

fn put_header(header: &mut [u8], id: u64, action: u32, transaction: u32) {
    header[..8].copy_from_slice(&id.to_be_bytes());
    header[8..12].copy_from_slice(&action.to_be_bytes());
    header[12..16].copy_from_slice(&transaction.to_be_bytes());
}

pub fn build_udp_connect_request(transaction: u32) -> [u8; 16] {
    let mut packet = [0; 16];
    put_header(&mut packet, 0x0417_2710_1980, 0, transaction);
    packet
}

pub fn build_udp_announce_request(
    id: u64,
    transaction: u32,
    req: &AnnounceRequest<'_>,
) -> [u8; 98] {
    let mut packet = [0; 98];
    put_header(&mut packet, id, 1, transaction);
    packet[16..36].copy_from_slice(&req.info_hash);
    packet[36..56].copy_from_slice(&req.peer_id);
    packet[56..64].copy_from_slice(&req.downloaded.to_be_bytes());
    packet[64..72].copy_from_slice(&req.left.to_be_bytes());
    packet[72..80].copy_from_slice(&req.uploaded.to_be_bytes());
    packet[83] = match req.event {
        TrackerEvent::None => 0,
        TrackerEvent::Completed => 1,
        TrackerEvent::Started => 2,
        TrackerEvent::Stopped => 3,
    };
    packet[88..92].copy_from_slice(b"HBRU");
    packet[92..96].copy_from_slice(&req.numwant.to_be_bytes());
    packet[96..98].copy_from_slice(&req.port.to_be_bytes());
    packet
}

pub fn build_udp_scrape_request(id: u64, transaction: u32, hashes: &[InfoHash]) -> Result<Vec<u8>> {
    let len = hashes
        .len()
        .checked_mul(20)
        .and_then(|n| n.checked_add(16))
        .ok_or_else(|| Error::out_of_range("UDP tracker scrape request too large"))?;
    let mut packet = Vec::new();
    packet
        .try_reserve_exact(len)
        .map_err(|_| Error::out_of_range("UDP tracker scrape request too large"))?;
    packet.resize(16, 0);
    put_header(&mut packet, id, 2, transaction);
    for hash in hashes {
        packet.extend_from_slice(hash);
    }
    Ok(packet)
}

fn response_action(data: &[u8], transaction: u32, mismatch: &str) -> Result<u32> {
    let action = read_u32(&data[..4]);
    if read_u32(&data[4..8]) != transaction {
        return Err(Error::protocol(mismatch));
    }
    if action == 3 {
        let message = String::from_utf8_lossy(&data[8..]);
        return Err(Error::protocol(format!("UDP tracker error: {message}")));
    }
    Ok(action)
}

pub fn parse_udp_connect_response(data: &[u8], transaction: u32) -> Result<u64> {
    if data.len() < 16 {
        return Err(Error::parse("UDP tracker connect response too short"));
    }
    if response_action(data, transaction, "UDP tracker transaction_id mismatch")? != 0 {
        return Err(Error::protocol("Invalid UDP tracker connect action"));
    }
    Ok(u64::from_be_bytes(
        data[8..16].try_into().expect("eight-byte connection id"),
    ))
}

pub fn parse_udp_announce_response(
    data: &[u8],
    transaction: u32,
    ipv6: bool,
) -> Result<TrackerResponse> {
    if data.len() < 8 {
        return Err(Error::parse("UDP tracker response too short"));
    }
    if response_action(
        data,
        transaction,
        "UDP tracker announce transaction_id mismatch",
    )? != 1
        || data.len() < 20
    {
        return Err(Error::parse("Invalid UDP tracker announce response"));
    }
    Ok(TrackerResponse {
        interval_sec: read_u32(&data[8..12]).max(1),
        leechers: read_u32(&data[12..16]),
        seeders: read_u32(&data[16..20]),
        peers: unpack_compact_peers(&data[20..], ipv6),
        ..TrackerResponse::default()
    })
}

pub fn parse_udp_scrape_response(
    data: &[u8],
    transaction: u32,
    expected: usize,
) -> Result<Vec<ScrapeStats>> {
    if data.len() < 8 {
        return Err(Error::protocol("UDP tracker scrape response too short"));
    }
    if response_action(
        data,
        transaction,
        "UDP tracker scrape transaction_id mismatch",
    )? != 2
        || expected > (data.len() - 8) / 12
    {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid UDP tracker scrape response",
        ));
    }
    Ok(data[8..]
        .as_chunks::<12>()
        .0
        .iter()
        .take(expected)
        .map(|chunk| ScrapeStats {
            seeders: read_u32(&chunk[..4]),
            completed: read_u32(&chunk[4..8]),
            leechers: read_u32(&chunk[8..]),
        })
        .collect())
}
