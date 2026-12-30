use std::collections::BTreeMap;
use std::fmt::Write as _;

use crate::error::{Error, Result};
use crate::krpc_codec::Endpoint;
use crate::peer_codec::IpAddr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(u8)]
pub enum BencodeTag {
    Int = 0,
    Bytes = 1,
    List = 2,
    Dict = 3,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FlatNode {
    pub tag: BencodeTag,
    pub int_val: i64,
    pub offset: usize,
    pub len: usize,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DecodeOutput {
    pub nodes: Vec<FlatNode>,
    pub consumed: usize,
    pub raw_info: Option<(usize, usize)>,
}

struct Decoder<'a> {
    bytes: &'a [u8],
    max_depth: usize,
    pos: usize,
    nodes: Vec<FlatNode>,
    raw_info: Option<(usize, usize)>,
}

impl<'a> Decoder<'a> {
    fn new(bytes: &'a [u8], max_depth: usize) -> Self {
        Self {
            bytes,
            max_depth,
            pos: 0,
            nodes: Vec::new(),
            raw_info: None,
        }
    }

    fn parse_value(&mut self, depth: usize, track_top_info: bool) -> Result<()> {
        if depth > self.max_depth {
            return Err(Error::parse("Bencode nesting depth exceeds maximum"));
        }
        let &ch = self
            .bytes
            .get(self.pos)
            .ok_or_else(|| Error::parse("Unexpected end of Bencode input"))?;

        match ch {
            b'i' => self.parse_int(),
            b'l' => self.parse_list(depth),
            b'd' => self.parse_dict(depth, track_top_info),
            b'0'..=b'9' => self.parse_byte_string().map(|_| ()),
            _ => Err(Error::parse("Invalid Bencode type prefix")),
        }
    }

    fn parse_int(&mut self) -> Result<()> {
        self.pos += 1; // consume 'i'
        let start = self.pos;
        while self.pos < self.bytes.len() && self.bytes[self.pos] != b'e' {
            self.pos += 1;
        }
        if self.pos >= self.bytes.len() {
            return Err(Error::parse("Unterminated Bencode integer"));
        }
        let end = self.pos;
        self.pos += 1; // consume 'e'

        if start == end {
            return Err(Error::parse("Empty Bencode integer"));
        }

        let slice = &self.bytes[start..end];
        if slice == b"-0" {
            return Err(Error::parse("Negative zero is invalid in Bencode"));
        }
        if slice.len() > 1 && slice[0] == b'0' {
            return Err(Error::parse("Leading zero in Bencode integer"));
        }
        if slice.len() > 2 && slice[0] == b'-' && slice[1] == b'0' {
            return Err(Error::parse("Leading zero in negative Bencode integer"));
        }

        let text = std::str::from_utf8(slice)
            .map_err(|_| Error::parse("Invalid or out-of-range Bencode integer"))?;
        let val = text
            .parse::<i64>()
            .map_err(|_| Error::parse("Invalid or out-of-range Bencode integer"))?;

        self.nodes.push(FlatNode {
            tag: BencodeTag::Int,
            int_val: val,
            offset: 0,
            len: 0,
        });
        Ok(())
    }

    fn parse_byte_string(&mut self) -> Result<(usize, usize)> {
        let len_start = self.pos;
        while self.pos < self.bytes.len() && self.bytes[self.pos] != b':' {
            if !self.bytes[self.pos].is_ascii_digit() {
                return Err(Error::parse("Non-digit in Bencode string length"));
            }
            self.pos += 1;
        }
        if self.pos >= self.bytes.len() {
            return Err(Error::parse("Missing ':' in Bencode byte string"));
        }
        let len_end = self.pos;
        self.pos += 1; // consume ':'

        let len_slice = &self.bytes[len_start..len_end];
        if len_slice.is_empty() || (len_slice.len() > 1 && len_slice[0] == b'0') {
            return Err(Error::parse("Invalid Bencode string length prefix"));
        }

        let len_str = std::str::from_utf8(len_slice)
            .map_err(|_| Error::parse("Bencode string length overflow"))?;
        let byte_len = len_str
            .parse::<usize>()
            .map_err(|_| Error::parse("Bencode string length overflow"))?;

        if byte_len > self.bytes.len() - self.pos {
            return Err(Error::parse("Truncated Bencode byte string"));
        }

        let offset = self.pos;
        self.pos += byte_len;
        self.nodes.push(FlatNode {
            tag: BencodeTag::Bytes,
            int_val: 0,
            offset,
            len: byte_len,
        });
        Ok((offset, byte_len))
    }

    fn parse_list(&mut self, depth: usize) -> Result<()> {
        self.pos += 1; // consume 'l'
        let node_idx = self.nodes.len();
        self.nodes.push(FlatNode {
            tag: BencodeTag::List,
            int_val: 0,
            offset: 0,
            len: 0,
        });

        let mut count = 0usize;
        while self.pos < self.bytes.len() && self.bytes[self.pos] != b'e' {
            self.parse_value(depth + 1, false)?;
            count += 1;
        }
        if self.pos >= self.bytes.len() {
            return Err(Error::parse("Unterminated Bencode list"));
        }
        self.pos += 1; // consume 'e'
        self.nodes[node_idx].len = count;
        Ok(())
    }

    fn parse_dict(&mut self, depth: usize, track_top_info: bool) -> Result<()> {
        self.pos += 1; // consume 'd'
        let node_idx = self.nodes.len();
        self.nodes.push(FlatNode {
            tag: BencodeTag::Dict,
            int_val: 0,
            offset: 0,
            len: 0,
        });

        let mut pair_count = 0usize;
        while self.pos < self.bytes.len() && self.bytes[self.pos] != b'e' {
            if !self.bytes[self.pos].is_ascii_digit() {
                return Err(Error::parse("Bencode dictionary key must be a byte string"));
            }
            let (key_off, key_len) = self.parse_byte_string()?;
            let is_top_info =
                track_top_info && depth == 0 && &self.bytes[key_off..key_off + key_len] == b"info";

            let val_node_idx = self.nodes.len();
            let val_start = self.pos;
            self.parse_value(depth + 1, false)?;
            if is_top_info {
                if self.nodes[val_node_idx].tag != BencodeTag::Dict {
                    return Err(Error::parse("Torrent 'info' field must be a dictionary"));
                }
                self.raw_info = Some((val_start, self.pos - val_start));
            }
            pair_count += 1;
        }
        if self.pos >= self.bytes.len() {
            return Err(Error::parse("Unterminated Bencode dictionary"));
        }
        self.pos += 1; // consume 'e'
        self.nodes[node_idx].len = pair_count;
        Ok(())
    }
}

pub fn decode(
    input: &[u8],
    max_depth: usize,
    allow_trailing: bool,
    track_top_info: bool,
) -> Result<DecodeOutput> {
    let mut decoder = Decoder::new(input, max_depth);
    decoder.parse_value(0, track_top_info)?;
    if !allow_trailing && decoder.pos != input.len() {
        return Err(Error::parse(if track_top_info {
            "Trailing bytes after torrent Bencode root"
        } else {
            "Trailing bytes after Bencode value"
        }));
    }
    if track_top_info {
        if decoder.nodes.first().map(|n| n.tag) != Some(BencodeTag::Dict) {
            return Err(Error::parse("Torrent root must be a Bencode dictionary"));
        }
        if decoder.raw_info.is_none() {
            return Err(Error::parse("Torrent dictionary missing 'info' section"));
        }
    }
    Ok(DecodeOutput {
        nodes: decoder.nodes,
        consumed: decoder.pos,
        raw_info: decoder.raw_info,
    })
}

pub fn encode(nodes: &[FlatNode], byte_slab: &[u8]) -> Result<Vec<u8>> {
    if nodes.is_empty() {
        return Err(Error::invalid_argument("Empty Bencode node stream"));
    }

    let mut out = Vec::with_capacity(byte_slab.len().saturating_add(nodes.len() * 4));
    let mut idx = 0usize;
    let mut tmp = String::new();

    fn encode_at(
        nodes: &[FlatNode],
        slab: &[u8],
        idx: &mut usize,
        out: &mut Vec<u8>,
        tmp: &mut String,
    ) -> Result<()> {
        let node = nodes
            .get(*idx)
            .ok_or_else(|| Error::invalid_argument("Truncated Bencode node stream"))?;
        *idx += 1;

        match node.tag {
            BencodeTag::Int => {
                tmp.clear();
                let _ = write!(tmp, "i{}e", node.int_val);
                out.extend_from_slice(tmp.as_bytes());
            }
            BencodeTag::Bytes => {
                let end = node
                    .offset
                    .checked_add(node.len)
                    .ok_or_else(|| Error::out_of_range("Bencode byte slice overflow"))?;
                let slice = slab
                    .get(node.offset..end)
                    .ok_or_else(|| Error::out_of_range("Bencode byte slice out of bounds"))?;
                tmp.clear();
                let _ = write!(tmp, "{}:", slice.len());
                out.extend_from_slice(tmp.as_bytes());
                out.extend_from_slice(slice);
            }
            BencodeTag::List => {
                out.push(b'l');
                for _ in 0..node.len {
                    encode_at(nodes, slab, idx, out, tmp)?;
                }
                out.push(b'e');
            }
            BencodeTag::Dict => {
                out.push(b'd');
                for _ in 0..node.len {
                    let key_node = nodes
                        .get(*idx)
                        .ok_or_else(|| Error::invalid_argument("Missing Bencode dict key"))?;
                    if key_node.tag != BencodeTag::Bytes {
                        return Err(Error::invalid_argument(
                            "Bencode dict key must be byte string",
                        ));
                    }
                    encode_at(nodes, slab, idx, out, tmp)?;
                    encode_at(nodes, slab, idx, out, tmp)?;
                }
                out.push(b'e');
            }
        }
        Ok(())
    }

    encode_at(nodes, byte_slab, &mut idx, &mut out, &mut tmp)?;
    if idx != nodes.len() {
        return Err(Error::invalid_argument(
            "Trailing nodes in Bencode encode stream",
        ));
    }
    Ok(out)
}

pub(crate) type BorrowedDict<'a> = BTreeMap<&'a [u8], BVal<'a>>;

#[derive(Debug)]
pub(crate) enum BVal<'a> {
    Int(i64),
    Bytes(&'a [u8]),
    List(Vec<Self>),
    Dict(BorrowedDict<'a>),
}

impl<'a> BVal<'a> {
    pub(crate) fn get(&self, key: &[u8]) -> Option<&Self> {
        self.as_dict()?.get(key)
    }

    pub(crate) fn as_bytes(&self) -> Option<&'a [u8]> {
        match self {
            Self::Bytes(val) => Some(val),
            _ => None,
        }
    }

    pub(crate) fn as_int(&self) -> Option<i64> {
        match self {
            Self::Int(val) => Some(*val),
            _ => None,
        }
    }

    pub(crate) fn as_list(&self) -> Option<&[Self]> {
        match self {
            Self::List(val) => Some(val),
            _ => None,
        }
    }

    pub(crate) fn as_dict(&self) -> Option<&BorrowedDict<'a>> {
        match self {
            Self::Dict(val) => Some(val),
            _ => None,
        }
    }
}

pub(crate) struct DecodedTree<'a> {
    pub(crate) root: BVal<'a>,
    pub(crate) consumed: usize,
    pub(crate) raw_info: Option<&'a [u8]>,
}

pub(crate) fn decode_tree(
    input: &[u8],
    max_depth: usize,
    allow_trailing: bool,
    track_top_info: bool,
) -> Result<DecodedTree<'_>> {
    fn build<'a>(nodes: &mut impl Iterator<Item = FlatNode>, input: &'a [u8]) -> BVal<'a> {
        let node = nodes.next().expect("decoder emits complete node stream");
        match node.tag {
            BencodeTag::Int => BVal::Int(node.int_val),
            BencodeTag::Bytes => BVal::Bytes(&input[node.offset..node.offset + node.len]),
            BencodeTag::List => BVal::List((0..node.len).map(|_| build(nodes, input)).collect()),
            BencodeTag::Dict => {
                let mut entries = BTreeMap::new();
                for _ in 0..node.len {
                    let key = build(nodes, input)
                        .as_bytes()
                        .expect("decoder requires byte keys");
                    entries.insert(key, build(nodes, input));
                }
                BVal::Dict(entries)
            }
        }
    }

    let decoded = decode(input, max_depth, allow_trailing, track_top_info)?;
    Ok(DecodedTree {
        root: build(&mut decoded.nodes.into_iter(), input),
        consumed: decoded.consumed,
        raw_info: decoded.raw_info.map(|(off, len)| &input[off..off + len]),
    })
}

pub(crate) enum OwnedBVal {
    Int(i64),
    Bytes(Vec<u8>),
    List(Vec<Self>),
    Dict(BTreeMap<Vec<u8>, Self>),
}

pub(crate) fn encode_tree(root: &OwnedBVal) -> Vec<u8> {
    fn push_bytes(bytes: &[u8], nodes: &mut Vec<FlatNode>, slab: &mut Vec<u8>) {
        nodes.push(FlatNode {
            tag: BencodeTag::Bytes,
            int_val: 0,
            offset: slab.len(),
            len: bytes.len(),
        });
        slab.extend_from_slice(bytes);
    }

    fn flatten(val: &OwnedBVal, nodes: &mut Vec<FlatNode>, slab: &mut Vec<u8>) {
        match val {
            OwnedBVal::Int(int_val) => nodes.push(FlatNode {
                tag: BencodeTag::Int,
                int_val: *int_val,
                offset: 0,
                len: 0,
            }),
            OwnedBVal::Bytes(bytes) => push_bytes(bytes, nodes, slab),
            OwnedBVal::List(items) => {
                nodes.push(FlatNode {
                    tag: BencodeTag::List,
                    int_val: 0,
                    offset: 0,
                    len: items.len(),
                });
                for item in items {
                    flatten(item, nodes, slab);
                }
            }
            OwnedBVal::Dict(entries) => {
                nodes.push(FlatNode {
                    tag: BencodeTag::Dict,
                    int_val: 0,
                    offset: 0,
                    len: entries.len(),
                });
                for (key, item) in entries {
                    push_bytes(key, nodes, slab);
                    flatten(item, nodes, slab);
                }
            }
        }
    }

    let mut nodes = Vec::new();
    let mut slab = Vec::new();
    flatten(root, &mut nodes, &mut slab);
    encode(&nodes, &slab).expect("flatten produces a complete node stream")
}

pub(crate) fn pack_compact_peers(peers: &[Endpoint], ipv6: bool) -> Vec<u8> {
    let mut out = Vec::new();
    for peer in peers {
        match peer.ip {
            IpAddr::V4(ip) if !ipv6 => out.extend_from_slice(&ip),
            IpAddr::V6(ip) if ipv6 => out.extend_from_slice(&ip),
            _ => continue,
        }
        out.extend_from_slice(&peer.port.to_be_bytes());
    }
    out
}

pub(crate) fn unpack_compact_peers(raw: &[u8], ipv6: bool) -> Vec<Endpoint> {
    fn peer(ip: IpAddr, port: [u8; 2]) -> Option<Endpoint> {
        let port = u16::from_be_bytes(port);
        (port != 0).then_some(Endpoint { ip, port })
    }
    if ipv6 {
        raw.as_chunks::<18>()
            .0
            .iter()
            .filter_map(|entry| {
                let ip = entry[..16].try_into().expect("sixteen address bytes");
                peer(IpAddr::V6(ip), [entry[16], entry[17]])
            })
            .collect()
    } else {
        raw.as_chunks::<6>()
            .0
            .iter()
            .filter_map(|&[a, b, c, d, hi, lo]| peer(IpAddr::V4([a, b, c, d]), [hi, lo]))
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tree_uses_sorted_byte_keys_and_last_duplicate_value() {
        let input = b"d1:\xffi3e1:zi1e1:zi2eeextra";
        let decoded = decode_tree(input, 64, true, false).unwrap();
        assert_eq!(decoded.consumed, input.len() - 5);
        let entries = decoded.root.as_dict().unwrap();
        assert_eq!(entries.keys().copied().collect::<Vec<_>>(), [b"z", b"\xff"]);
        assert_eq!(decoded.root.get(b"z").and_then(BVal::as_int), Some(2));
        let tree = OwnedBVal::Dict(
            [
                (b"\xff".to_vec(), OwnedBVal::Int(3)),
                (b"z".to_vec(), OwnedBVal::Int(2)),
            ]
            .into(),
        );
        assert_eq!(encode_tree(&tree), b"d1:zi2e1:\xffi3ee");
    }

    #[test]
    fn compact_peer_lists_keep_family_and_skip_invalid_decoded_entries() {
        let v4 = Endpoint {
            ip: IpAddr::V4([127, 0, 0, 1]),
            port: 6881,
        };
        let v6 = Endpoint {
            ip: IpAddr::V6([1; 16]),
            port: 6881,
        };
        let zero = Endpoint { port: 0, ..v4 };
        assert_eq!(
            pack_compact_peers(&[v4, v6, zero], false),
            b"\x7f\x00\x00\x01\x1a\xe1\x7f\x00\x00\x01\x00\x00"
        );
        let raw = b"\x01\x02\x03\x04\x00\x00\x7f\x00\x00\x01\x1a\xe1\x01";
        assert_eq!(unpack_compact_peers(raw, false), [v4]);
        let mut raw6 = vec![1; 16];
        raw6.extend_from_slice(b"\x1a\xe1");
        assert_eq!(pack_compact_peers(&[v4, v6], true), raw6);
        assert_eq!(unpack_compact_peers(&raw6, true), [v6]);
    }

    #[test]
    fn decodes_and_round_trips_canonical_types() {
        let input = b"d3:bar4:spam3:fooli42ei-7eee";
        let decoded = decode(input, 64, false, false).unwrap();
        assert_eq!(decoded.consumed, input.len());
        assert_eq!(encode(&decoded.nodes, input).unwrap(), input);
    }

    #[test]
    fn rejects_malformed_inputs() {
        for bad in [
            b"".as_slice(),
            b"i03e",
            b"i-0e",
            b"ie",
            b"i12eTRAILING",
            b"04:spam",
            b"9999999999999:abc",
            b"4:sp",
            b"li1e",
            b"d3:keyi1e",
        ] {
            assert!(
                decode(bad, 64, false, false).is_err(),
                "expected error for {bad:?}"
            );
        }
    }

    #[test]
    fn enforces_max_depth() {
        let mut deep = vec![b'l'; 70];
        deep.extend_from_slice(b"i1e");
        deep.extend(std::iter::repeat_n(b'e', 70));
        assert!(decode(&deep, 64, false, false).is_err());
    }

    #[test]
    fn extracts_raw_info_slice_verbatim() {
        let raw_info = b"d1:zi1e1:a4:teste";
        let mut torrent = b"d8:announce4:http4:info".to_vec();
        torrent.extend_from_slice(raw_info);
        torrent.push(b'e');

        let decoded = decode(&torrent, 64, false, true).unwrap();
        let (off, len) = decoded.raw_info.unwrap();
        assert_eq!(&torrent[off..off + len], raw_info);
    }
}
