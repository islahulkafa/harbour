use crate::bencode::{BencodeTag, FlatNode, decode as bencode_decode, encode as bencode_encode};
use crate::error::{Error, Result};
use crate::peer_codec::IpAddr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Endpoint {
    pub ip: IpAddr,
    pub port: u16,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DhtNodeInfo {
    pub id: [u8; 20],
    pub ep: Endpoint,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(u8)]
pub enum KrpcType {
    Query = 0,
    Response = 1,
    Error = 2,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct KrpcMessage {
    pub msg_type: KrpcType,
    pub transaction_id: Vec<u8>,
    pub method: Vec<u8>,
    pub sender_id: [u8; 20],
    pub target_or_info_hash: [u8; 20],
    pub announce_port: u16,
    pub implied_port: bool,
    pub token: Vec<u8>,
    pub peers: Vec<Endpoint>,
    pub nodes: Vec<DhtNodeInfo>,
    pub has_want: bool,
    pub want_v4: bool,
    pub want_v6: bool,
    pub scrape: bool,
    pub seed: bool,
    pub read_only: bool,
    pub external_ip: Option<IpAddr>,
    pub bf_seeders: Option<[u8; 256]>,
    pub bf_peers: Option<[u8; 256]>,
    pub error_code: i64,
    pub error_message: Vec<u8>,
}

impl KrpcMessage {
    fn empty(msg_type: KrpcType, tx_id: Vec<u8>) -> Self {
        Self {
            msg_type,
            transaction_id: tx_id,
            method: Vec::new(),
            sender_id: [0u8; 20],
            target_or_info_hash: [0u8; 20],
            announce_port: 0,
            implied_port: false,
            token: Vec::new(),
            peers: Vec::new(),
            nodes: Vec::new(),
            has_want: false,
            want_v4: false,
            want_v6: false,
            scrape: false,
            seed: false,
            read_only: false,
            external_ip: None,
            bf_seeders: None,
            bf_peers: None,
            error_code: 0,
            error_message: Vec::new(),
        }
    }
}

#[derive(Debug, Clone)]
enum BVal<'a> {
    Int(i64),
    Bytes(&'a [u8]),
    List(Vec<BVal<'a>>),
    Dict(Vec<(&'a [u8], BVal<'a>)>),
}

impl<'a> BVal<'a> {
    fn get(&self, key: &[u8]) -> Option<&BVal<'a>> {
        if let BVal::Dict(entries) = self {
            entries
                .iter()
                .rev()
                .find(|(k, _)| *k == key)
                .map(|(_, v)| v)
        } else {
            None
        }
    }

    fn as_bytes(&self) -> Option<&'a [u8]> {
        if let BVal::Bytes(b) = self {
            Some(*b)
        } else {
            None
        }
    }

    fn as_int(&self) -> Option<i64> {
        if let BVal::Int(i) = self {
            Some(*i)
        } else {
            None
        }
    }

    fn as_list(&self) -> Option<&[BVal<'a>]> {
        if let BVal::List(l) = self {
            Some(l)
        } else {
            None
        }
    }
}

fn build_tree<'a>(nodes: &[FlatNode], input: &'a [u8], idx: &mut usize) -> Result<BVal<'a>> {
    let n = nodes
        .get(*idx)
        .ok_or_else(|| Error::parse("Truncated KRPC bencode node stream"))?;
    *idx += 1;
    match n.tag {
        BencodeTag::Int => Ok(BVal::Int(n.int_val)),
        BencodeTag::Bytes => Ok(BVal::Bytes(&input[n.offset..n.offset + n.len])),
        BencodeTag::List => {
            let mut items = Vec::with_capacity(n.len);
            for _ in 0..n.len {
                items.push(build_tree(nodes, input, idx)?);
            }
            Ok(BVal::List(items))
        }
        BencodeTag::Dict => {
            let mut pairs = Vec::with_capacity(n.len);
            for _ in 0..n.len {
                let k = build_tree(nodes, input, idx)?
                    .as_bytes()
                    .ok_or_else(|| Error::parse("KRPC dict key must be bytes"))?;
                let v = build_tree(nodes, input, idx)?;
                pairs.push((k, v));
            }
            Ok(BVal::Dict(pairs))
        }
    }
}

fn read_id(dict: &BVal<'_>, key: &[u8]) -> Option<[u8; 20]> {
    let b = dict.get(key)?.as_bytes()?;
    if b.len() != 20 {
        return None;
    }
    let mut id = [0u8; 20];
    id.copy_from_slice(b);
    Some(id)
}

fn decode_compact_nodes(raw: &[u8], out: &mut Vec<DhtNodeInfo>) {
    for chunk in raw.as_chunks::<26>().0 {
        let port = u16::from_be_bytes([chunk[24], chunk[25]]);
        if port != 0 {
            let mut id = [0u8; 20];
            id.copy_from_slice(&chunk[0..20]);
            out.push(DhtNodeInfo {
                id,
                ep: Endpoint {
                    ip: IpAddr::V4([chunk[20], chunk[21], chunk[22], chunk[23]]),
                    port,
                },
            });
        }
    }
}

fn decode_compact_nodes6(raw: &[u8], out: &mut Vec<DhtNodeInfo>) {
    for chunk in raw.as_chunks::<38>().0 {
        let port = u16::from_be_bytes([chunk[36], chunk[37]]);
        if port != 0 {
            let mut id = [0u8; 20];
            id.copy_from_slice(&chunk[0..20]);
            let mut v6 = [0u8; 16];
            v6.copy_from_slice(&chunk[20..36]);
            out.push(DhtNodeInfo {
                id,
                ep: Endpoint {
                    ip: IpAddr::V6(v6),
                    port,
                },
            });
        }
    }
}

fn decode_compact_ip(raw: &[u8]) -> Option<IpAddr> {
    if raw.len() == 6 || raw.len() == 4 {
        Some(IpAddr::V4([raw[0], raw[1], raw[2], raw[3]]))
    } else if raw.len() == 18 || raw.len() == 16 {
        let mut v6 = [0u8; 16];
        v6.copy_from_slice(&raw[0..16]);
        Some(IpAddr::V6(v6))
    } else {
        None
    }
}

fn encode_compact_endpoint(ep: &Endpoint) -> Vec<u8> {
    match ep.ip {
        IpAddr::V4(v4) => {
            let p = ep.port.to_be_bytes();
            vec![v4[0], v4[1], v4[2], v4[3], p[0], p[1]]
        }
        IpAddr::V6(v6) => {
            let mut out = Vec::with_capacity(18);
            out.extend_from_slice(&v6);
            out.extend_from_slice(&ep.port.to_be_bytes());
            out
        }
    }
}

fn encode_compact_nodes(nodes: &[DhtNodeInfo]) -> Vec<u8> {
    let mut out = Vec::with_capacity(nodes.len() * 26);
    for n in nodes {
        if let IpAddr::V4(v4) = n.ep.ip {
            out.extend_from_slice(&n.id);
            out.extend_from_slice(&v4);
            out.extend_from_slice(&n.ep.port.to_be_bytes());
        }
    }
    out
}

fn encode_compact_nodes6(nodes: &[DhtNodeInfo]) -> Vec<u8> {
    let mut out = Vec::with_capacity(nodes.len() * 38);
    for n in nodes {
        if let IpAddr::V6(v6) = n.ep.ip {
            out.extend_from_slice(&n.id);
            out.extend_from_slice(&v6);
            out.extend_from_slice(&n.ep.port.to_be_bytes());
        }
    }
    out
}

struct BBuilder {
    nodes: Vec<FlatNode>,
    slab: Vec<u8>,
}

impl BBuilder {
    fn new() -> Self {
        Self {
            nodes: Vec::new(),
            slab: Vec::new(),
        }
    }

    fn push_bytes(&mut self, b: &[u8]) {
        let offset = self.slab.len();
        self.slab.extend_from_slice(b);
        self.nodes.push(FlatNode {
            tag: BencodeTag::Bytes,
            int_val: 0,
            offset,
            len: b.len(),
        });
    }

    fn push_int(&mut self, v: i64) {
        self.nodes.push(FlatNode {
            tag: BencodeTag::Int,
            int_val: v,
            offset: 0,
            len: 0,
        });
    }

    fn begin_dict(&mut self) -> usize {
        let idx = self.nodes.len();
        self.nodes.push(FlatNode {
            tag: BencodeTag::Dict,
            int_val: 0,
            offset: 0,
            len: 0,
        });
        idx
    }

    fn begin_list(&mut self) -> usize {
        let idx = self.nodes.len();
        self.nodes.push(FlatNode {
            tag: BencodeTag::List,
            int_val: 0,
            offset: 0,
            len: 0,
        });
        idx
    }

    fn set_len(&mut self, idx: usize, len: usize) {
        self.nodes[idx].len = len;
    }

    fn finish(self) -> Vec<u8> {
        bencode_encode(&self.nodes, &self.slab).unwrap_or_default()
    }
}

pub fn build_ping_query(tx_id: &[u8], self_id: &[u8; 20], read_only: bool) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    b.push_bytes(b"a");
    let a = b.begin_dict();
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    b.set_len(a, 1);
    count += 1;
    b.push_bytes(b"q");
    b.push_bytes(b"ping");
    count += 1;
    if read_only {
        b.push_bytes(b"ro");
        b.push_int(1);
        count += 1;
    }
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"q");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

pub fn build_find_node_query(
    tx_id: &[u8],
    self_id: &[u8; 20],
    target: &[u8; 20],
    want_v4: bool,
    want_v6: bool,
    read_only: bool,
) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    b.push_bytes(b"a");
    let a = b.begin_dict();
    let mut a_count = 0;
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    a_count += 1;
    b.push_bytes(b"target");
    b.push_bytes(target);
    a_count += 1;
    if want_v4 || want_v6 {
        b.push_bytes(b"want");
        let w = b.begin_list();
        let mut wc = 0;
        if want_v4 {
            b.push_bytes(b"n4");
            wc += 1;
        }
        if want_v6 {
            b.push_bytes(b"n6");
            wc += 1;
        }
        b.set_len(w, wc);
        a_count += 1;
    }
    b.set_len(a, a_count);
    count += 1;
    b.push_bytes(b"q");
    b.push_bytes(b"find_node");
    count += 1;
    if read_only {
        b.push_bytes(b"ro");
        b.push_int(1);
        count += 1;
    }
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"q");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

pub fn build_get_peers_query(
    tx_id: &[u8],
    self_id: &[u8; 20],
    info_hash: &[u8; 20],
    want_v4: bool,
    want_v6: bool,
    scrape: bool,
    read_only: bool,
) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    b.push_bytes(b"a");
    let a = b.begin_dict();
    let mut a_count = 0;
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    a_count += 1;
    b.push_bytes(b"info_hash");
    b.push_bytes(info_hash);
    a_count += 1;
    if scrape {
        b.push_bytes(b"scrape");
        b.push_int(1);
        a_count += 1;
    }
    if want_v4 || want_v6 {
        b.push_bytes(b"want");
        let w = b.begin_list();
        let mut wc = 0;
        if want_v4 {
            b.push_bytes(b"n4");
            wc += 1;
        }
        if want_v6 {
            b.push_bytes(b"n6");
            wc += 1;
        }
        b.set_len(w, wc);
        a_count += 1;
    }
    b.set_len(a, a_count);
    count += 1;
    b.push_bytes(b"q");
    b.push_bytes(b"get_peers");
    count += 1;
    if read_only {
        b.push_bytes(b"ro");
        b.push_int(1);
        count += 1;
    }
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"q");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

#[allow(clippy::too_many_arguments)]
pub fn build_announce_peer_query(
    tx_id: &[u8],
    self_id: &[u8; 20],
    info_hash: &[u8; 20],
    port: u16,
    token: &[u8],
    implied_port: bool,
    want_v4: bool,
    want_v6: bool,
    seed: bool,
    read_only: bool,
) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    b.push_bytes(b"a");
    let a = b.begin_dict();
    let mut a_count = 0;
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    a_count += 1;
    if implied_port {
        b.push_bytes(b"implied_port");
        b.push_int(1);
        a_count += 1;
    }
    b.push_bytes(b"info_hash");
    b.push_bytes(info_hash);
    a_count += 1;
    b.push_bytes(b"port");
    b.push_int(port as i64);
    a_count += 1;
    if seed {
        b.push_bytes(b"seed");
        b.push_int(1);
        a_count += 1;
    }
    b.push_bytes(b"token");
    b.push_bytes(token);
    a_count += 1;
    if want_v4 || want_v6 {
        b.push_bytes(b"want");
        let w = b.begin_list();
        let mut wc = 0;
        if want_v4 {
            b.push_bytes(b"n4");
            wc += 1;
        }
        if want_v6 {
            b.push_bytes(b"n6");
            wc += 1;
        }
        b.set_len(w, wc);
        a_count += 1;
    }
    b.set_len(a, a_count);
    count += 1;
    b.push_bytes(b"q");
    b.push_bytes(b"announce_peer");
    count += 1;
    if read_only {
        b.push_bytes(b"ro");
        b.push_int(1);
        count += 1;
    }
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"q");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

pub fn build_ping_response(
    tx_id: &[u8],
    self_id: &[u8; 20],
    external_ep: Option<&Endpoint>,
) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    if let Some(ep) = external_ep {
        b.push_bytes(b"ip");
        b.push_bytes(&encode_compact_endpoint(ep));
        count += 1;
    }
    b.push_bytes(b"r");
    let r = b.begin_dict();
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    b.set_len(r, 1);
    count += 1;
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"r");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

pub fn build_find_node_response(
    tx_id: &[u8],
    self_id: &[u8; 20],
    nodes: &[DhtNodeInfo],
    include_v4: bool,
    include_v6: bool,
    external_ep: Option<&Endpoint>,
) -> Vec<u8> {
    let n4 = if include_v4 {
        encode_compact_nodes(nodes)
    } else {
        Vec::new()
    };
    let n6 = if include_v6 {
        encode_compact_nodes6(nodes)
    } else {
        Vec::new()
    };

    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    if let Some(ep) = external_ep {
        b.push_bytes(b"ip");
        b.push_bytes(&encode_compact_endpoint(ep));
        count += 1;
    }
    b.push_bytes(b"r");
    let r = b.begin_dict();
    let mut r_count = 0;
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    r_count += 1;
    if include_v4 && (!n4.is_empty() || n6.is_empty()) {
        b.push_bytes(b"nodes");
        b.push_bytes(&n4);
        r_count += 1;
    }
    if include_v6 && !n6.is_empty() {
        b.push_bytes(b"nodes6");
        b.push_bytes(&n6);
        r_count += 1;
    }
    b.set_len(r, r_count);
    count += 1;
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"r");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

#[allow(clippy::too_many_arguments)]
pub fn build_get_peers_response(
    tx_id: &[u8],
    self_id: &[u8; 20],
    token: &[u8],
    peers: &[Endpoint],
    nodes: &[DhtNodeInfo],
    include_v4: bool,
    include_v6: bool,
    external_ep: Option<&Endpoint>,
    bf_seeders: Option<&[u8; 256]>,
    bf_peers: Option<&[u8; 256]>,
) -> Vec<u8> {
    let filtered_vals: Vec<Vec<u8>> = peers
        .iter()
        .filter(|ep| {
            matches!(ep.ip, IpAddr::V4(_)) && include_v4
                || matches!(ep.ip, IpAddr::V6(_)) && include_v6
        })
        .map(encode_compact_endpoint)
        .collect();

    let mut b = BBuilder::new();
    let root = b.begin_dict();
    let mut count = 0;
    if let Some(ep) = external_ep {
        b.push_bytes(b"ip");
        b.push_bytes(&encode_compact_endpoint(ep));
        count += 1;
    }
    b.push_bytes(b"r");
    let r = b.begin_dict();
    let mut r_count = 0;
    if let Some(bf) = bf_peers {
        b.push_bytes(b"BFpe");
        b.push_bytes(bf);
        r_count += 1;
    }
    if let Some(bf) = bf_seeders {
        b.push_bytes(b"BFsd");
        b.push_bytes(bf);
        r_count += 1;
    }
    b.push_bytes(b"id");
    b.push_bytes(self_id);
    r_count += 1;
    if !nodes.is_empty() || filtered_vals.is_empty() {
        let n4 = if include_v4 {
            encode_compact_nodes(nodes)
        } else {
            Vec::new()
        };
        let n6 = if include_v6 {
            encode_compact_nodes6(nodes)
        } else {
            Vec::new()
        };
        if include_v4 && (!n4.is_empty() || (n6.is_empty() && filtered_vals.is_empty())) {
            b.push_bytes(b"nodes");
            b.push_bytes(&n4);
            r_count += 1;
        }
        if include_v6 && !n6.is_empty() {
            b.push_bytes(b"nodes6");
            b.push_bytes(&n6);
            r_count += 1;
        }
    }
    b.push_bytes(b"token");
    b.push_bytes(token);
    r_count += 1;
    if !filtered_vals.is_empty() {
        b.push_bytes(b"values");
        let list = b.begin_list();
        for v in &filtered_vals {
            b.push_bytes(v);
        }
        b.set_len(list, filtered_vals.len());
        r_count += 1;
    }
    b.set_len(r, r_count);
    count += 1;
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    count += 1;
    b.push_bytes(b"y");
    b.push_bytes(b"r");
    count += 1;
    b.set_len(root, count);
    b.finish()
}

pub fn build_error_response(tx_id: &[u8], code: i64, msg: &[u8]) -> Vec<u8> {
    let mut b = BBuilder::new();
    let root = b.begin_dict();
    b.push_bytes(b"e");
    let e = b.begin_list();
    b.push_int(code);
    b.push_bytes(msg);
    b.set_len(e, 2);
    b.push_bytes(b"t");
    b.push_bytes(tx_id);
    b.push_bytes(b"y");
    b.push_bytes(b"e");
    b.set_len(root, 3);
    b.finish()
}

pub fn parse(data: &[u8]) -> Result<KrpcMessage> {
    let decoded = bencode_decode(data, 64, false, false)?;
    let mut idx = 0;
    let root = build_tree(&decoded.nodes, data, &mut idx)?;
    if !matches!(root, BVal::Dict(_)) {
        return Err(Error::parse("KRPC packet is not a dictionary"));
    }

    let t = root
        .get(b"t")
        .and_then(|v| v.as_bytes())
        .ok_or_else(|| Error::parse("KRPC packet missing 't' or 'y'"))?;
    let y = root
        .get(b"y")
        .and_then(|v| v.as_bytes())
        .ok_or_else(|| Error::parse("KRPC packet missing 't' or 'y'"))?;

    let read_only = root
        .get(b"ro")
        .and_then(|v| v.as_int())
        .is_some_and(|i| i != 0);
    let external_ip = root
        .get(b"ip")
        .and_then(|v| v.as_bytes())
        .and_then(decode_compact_ip);

    match y {
        b"q" => {
            let q = root
                .get(b"q")
                .and_then(|v| v.as_bytes())
                .ok_or_else(|| Error::parse("KRPC query missing 'q' or 'a'"))?;
            let a = root
                .get(b"a")
                .filter(|v| matches!(v, BVal::Dict(_)))
                .ok_or_else(|| Error::parse("KRPC query missing 'q' or 'a'"))?;
            let sender_id = read_id(a, b"id")
                .ok_or_else(|| Error::parse("KRPC query missing 20-byte sender id"))?;
            let mut msg = KrpcMessage::empty(KrpcType::Query, t.to_vec());
            msg.method = q.to_vec();
            msg.sender_id = sender_id;
            msg.read_only = read_only;
            msg.external_ip = external_ip;
            if let Some(id) = read_id(a, b"target") {
                msg.target_or_info_hash = id;
            }
            if let Some(id) = read_id(a, b"info_hash") {
                msg.target_or_info_hash = id;
            }
            if let Some(p) = a.get(b"port").and_then(|v| v.as_int())
                && p > 0
                && p <= 65535
            {
                msg.announce_port = p as u16;
            }
            if let Some(v) = a.get(b"implied_port").and_then(|v| v.as_int()) {
                msg.implied_port = v != 0;
            }
            if let Some(v) = a.get(b"scrape").and_then(|v| v.as_int()) {
                msg.scrape = v != 0;
            }
            if let Some(v) = a.get(b"seed").and_then(|v| v.as_int()) {
                msg.seed = v != 0;
            }
            if let Some(tok) = a.get(b"token").and_then(|v| v.as_bytes()) {
                msg.token = tok.to_vec();
            }
            if let Some(want) = a.get(b"want").and_then(|v| v.as_list()) {
                msg.has_want = true;
                for w in want {
                    if let Some(s) = w.as_bytes() {
                        if s == b"n4" {
                            msg.want_v4 = true;
                        } else if s == b"n6" {
                            msg.want_v6 = true;
                        }
                    }
                }
            }
            Ok(msg)
        }
        b"r" => {
            let r = root
                .get(b"r")
                .filter(|v| matches!(v, BVal::Dict(_)))
                .ok_or_else(|| Error::parse("KRPC response missing 'r'"))?;
            let sender_id = read_id(r, b"id")
                .ok_or_else(|| Error::parse("KRPC response missing 20-byte id"))?;
            let mut msg = KrpcMessage::empty(KrpcType::Response, t.to_vec());
            msg.sender_id = sender_id;
            msg.read_only = read_only;
            msg.external_ip = external_ip;
            if let Some(tok) = r.get(b"token").and_then(|v| v.as_bytes()) {
                msg.token = tok.to_vec();
            }
            if let Some(raw) = r.get(b"nodes").and_then(|v| v.as_bytes()) {
                decode_compact_nodes(raw, &mut msg.nodes);
            }
            if let Some(raw) = r.get(b"nodes6").and_then(|v| v.as_bytes()) {
                decode_compact_nodes6(raw, &mut msg.nodes);
            }
            if let Some(raw) = r.get(b"BFsd").and_then(|v| v.as_bytes())
                && raw.len() == 256
            {
                let mut bf = [0u8; 256];
                bf.copy_from_slice(raw);
                msg.bf_seeders = Some(bf);
            }
            if let Some(raw) = r.get(b"BFpe").and_then(|v| v.as_bytes())
                && raw.len() == 256
            {
                let mut bf = [0u8; 256];
                bf.copy_from_slice(raw);
                msg.bf_peers = Some(bf);
            }
            if let Some(vals) = r.get(b"values").and_then(|v| v.as_list()) {
                for v in vals {
                    if let Some(s) = v.as_bytes() {
                        if s.len() == 6 {
                            let port = u16::from_be_bytes([s[4], s[5]]);
                            if port != 0 {
                                msg.peers.push(Endpoint {
                                    ip: IpAddr::V4([s[0], s[1], s[2], s[3]]),
                                    port,
                                });
                            }
                        } else if s.len() == 18 {
                            let port = u16::from_be_bytes([s[16], s[17]]);
                            if port != 0 {
                                let mut v6 = [0u8; 16];
                                v6.copy_from_slice(&s[0..16]);
                                msg.peers.push(Endpoint {
                                    ip: IpAddr::V6(v6),
                                    port,
                                });
                            }
                        }
                    }
                }
            }
            Ok(msg)
        }
        b"e" => {
            let mut msg = KrpcMessage::empty(KrpcType::Error, t.to_vec());
            msg.read_only = read_only;
            msg.external_ip = external_ip;
            if let Some(list) = root.get(b"e").and_then(|v| v.as_list())
                && list.len() >= 2
                && let (Some(code), Some(text)) = (list[0].as_int(), list[1].as_bytes())
            {
                msg.error_code = code;
                msg.error_message = text.to_vec();
            }
            Ok(msg)
        }
        _ => Err(Error::parse("Unknown KRPC message type")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trips_ping_and_get_peers() {
        let self_id = [0x11; 20];
        let ih = [0x22; 20];
        let q = build_get_peers_query(b"aa", &self_id, &ih, true, true, true, true);
        let parsed = parse(&q).unwrap();
        assert_eq!(parsed.msg_type, KrpcType::Query);
        assert_eq!(parsed.method, b"get_peers");
        assert_eq!(parsed.sender_id, self_id);
        assert_eq!(parsed.target_or_info_hash, ih);
        assert!(parsed.want_v4 && parsed.want_v6 && parsed.scrape && parsed.read_only);

        let err = build_error_response(b"bb", 201, b"Generic Error");
        let parsed_err = parse(&err).unwrap();
        assert_eq!(parsed_err.msg_type, KrpcType::Error);
        assert_eq!(parsed_err.error_code, 201);
        assert_eq!(parsed_err.error_message, b"Generic Error");
    }
}
