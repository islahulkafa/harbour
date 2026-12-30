use std::collections::BTreeMap;

use crate::bencode::{
    OwnedBVal, decode_tree, encode_tree, pack_compact_peers, unpack_compact_peers,
};
use crate::krpc_codec::Endpoint;
use crate::peer_codec::IpAddr;
use crate::{Error, ErrorCode, Result};

const MAX_METADATA_BYTES: u32 = 16 * 1024 * 1024;
const MAX_BENCODE_DEPTH: usize = 64;

#[derive(Debug, Default, PartialEq, Eq)]
pub struct ExtendedHandshake {
    pub ut_metadata_id: Option<u8>,
    pub ut_pex_id: Option<u8>,
    pub ut_holepunch_id: Option<u8>,
    pub metadata_size: u32,
    pub listen_port: u16,
    pub client_version: Vec<u8>,
    pub your_ip: Option<IpAddr>,
    pub reqq: Option<u32>,
    pub upload_only: bool,
}

fn field(map: &mut BTreeMap<Vec<u8>, OwnedBVal>, key: &[u8], value: OwnedBVal) {
    map.insert(key.to_vec(), value);
}

pub fn encode_extended_handshake(handshake: &ExtendedHandshake) -> Vec<u8> {
    use OwnedBVal::{Bytes, Dict, Int};
    let mut ids = BTreeMap::new();
    for (key, id) in [
        (b"ut_metadata".as_slice(), handshake.ut_metadata_id),
        (b"ut_pex", handshake.ut_pex_id),
        (b"ut_holepunch", handshake.ut_holepunch_id),
    ] {
        if let Some(id) = id {
            field(&mut ids, key, Int(i64::from(id)));
        }
    }
    let mut root = BTreeMap::new();
    field(&mut root, b"m", Dict(ids));
    if handshake.metadata_size != 0 {
        field(
            &mut root,
            b"metadata_size",
            Int(i64::from(handshake.metadata_size)),
        );
    }
    if handshake.listen_port != 0 {
        field(&mut root, b"p", Int(i64::from(handshake.listen_port)));
    }
    if let Some(reqq) = handshake.reqq.filter(|&n| n != 0) {
        field(&mut root, b"reqq", Int(i64::from(reqq)));
    }
    if handshake.upload_only {
        field(&mut root, b"upload_only", Int(1));
    }
    if let Some(ip) = &handshake.your_ip {
        let bytes = match ip {
            IpAddr::V4(bytes) => bytes.to_vec(),
            IpAddr::V6(bytes) => bytes.to_vec(),
        };
        field(&mut root, b"yourip", Bytes(bytes));
    }
    if !handshake.client_version.is_empty() {
        field(&mut root, b"v", Bytes(handshake.client_version.clone()));
    }
    encode_tree(&Dict(root))
}

pub fn parse_extended_handshake(data: &[u8]) -> Result<ExtendedHandshake> {
    let tree = decode_tree(data, MAX_BENCODE_DEPTH, false, false)?;
    let root = &tree.root;
    if root.as_dict().is_none() {
        return Err(Error::parse("Extended handshake is not a dictionary"));
    }
    let integer = |key: &[u8]| root.get(key).and_then(|v| v.as_int());
    let extension_id = |key: &[u8]| {
        u8::try_from(root.get(b"m")?.get(key)?.as_int()?)
            .ok()
            .filter(|&id| id != 0)
    };
    let your_ip = root
        .get(b"yourip")
        .and_then(|v| v.as_bytes())
        .and_then(|bytes| match bytes.len() {
            4 => bytes.try_into().ok().map(IpAddr::V4),
            16 => bytes.try_into().ok().map(IpAddr::V6),
            _ => None,
        });
    Ok(ExtendedHandshake {
        ut_metadata_id: extension_id(b"ut_metadata"),
        ut_pex_id: extension_id(b"ut_pex"),
        ut_holepunch_id: extension_id(b"ut_holepunch"),
        metadata_size: integer(b"metadata_size")
            .and_then(|v| u32::try_from(v).ok())
            .filter(|&v| v <= MAX_METADATA_BYTES)
            .unwrap_or_default(),
        listen_port: integer(b"p")
            .and_then(|v| u16::try_from(v).ok())
            .unwrap_or_default(),
        client_version: root
            .get(b"v")
            .and_then(|v| v.as_bytes())
            .unwrap_or_default()
            .to_vec(),
        your_ip,
        reqq: integer(b"reqq")
            .filter(|&v| v > 0)
            .map(|v| v.min(2000) as u32),
        upload_only: integer(b"upload_only").is_some_and(|v| v != 0),
    })
}

#[derive(Debug, PartialEq, Eq)]
pub struct MetadataMessage<'a> {
    pub kind: u8,
    pub piece: u32,
    pub total_size: u32,
    pub data: &'a [u8],
}

pub fn encode_metadata_message(message: MetadataMessage<'_>) -> Vec<u8> {
    use OwnedBVal::{Dict, Int};
    let mut dict = BTreeMap::new();
    field(&mut dict, b"msg_type", Int(i64::from(message.kind)));
    field(&mut dict, b"piece", Int(i64::from(message.piece)));
    if message.kind == 1 {
        field(&mut dict, b"total_size", Int(i64::from(message.total_size)));
    }
    let mut bytes = encode_tree(&Dict(dict));
    bytes.extend_from_slice(message.data);
    bytes
}

pub fn parse_metadata_message(data: &[u8]) -> Result<MetadataMessage<'_>> {
    let tree = decode_tree(data, MAX_BENCODE_DEPTH, true, false)?;
    let root = &tree.root;
    if root.as_dict().is_none() {
        return Err(Error::parse("Metadata message is not a dictionary"));
    }
    let (Some(kind), Some(piece)) = (
        root.get(b"msg_type").and_then(|v| v.as_int()),
        root.get(b"piece").and_then(|v| v.as_int()),
    ) else {
        return Err(Error::parse("Metadata message missing msg_type or piece"));
    };
    let Ok(piece) = u32::try_from(piece) else {
        return Err(Error::out_of_range("Invalid metadata msg_type or piece"));
    };
    if !(0..=2).contains(&kind) {
        return Err(Error::out_of_range("Invalid metadata msg_type or piece"));
    }
    Ok(MetadataMessage {
        kind: kind as u8,
        piece,
        total_size: root
            .get(b"total_size")
            .and_then(|v| v.as_int())
            .and_then(|n| u32::try_from(n).ok())
            .filter(|&n| n <= MAX_METADATA_BYTES)
            .unwrap_or_default(),
        data: &data[tree.consumed..],
    })
}

#[derive(Debug, PartialEq, Eq)]
pub struct PexMessage {
    pub added: Vec<Endpoint>,
    pub dropped: Vec<Endpoint>,
}

pub fn encode_pex_delta(added: &[Endpoint], dropped: &[Endpoint]) -> Vec<u8> {
    use OwnedBVal::{Bytes, Dict};
    let mut root = BTreeMap::new();
    let added4 = pack_compact_peers(added, false);
    let added6 = pack_compact_peers(added, true);
    let dropped6 = pack_compact_peers(dropped, true);
    field(&mut root, b"added.f", Bytes(vec![0; added4.len() / 6]));
    field(&mut root, b"added", Bytes(added4));
    field(
        &mut root,
        b"dropped",
        Bytes(pack_compact_peers(dropped, false)),
    );
    if !added6.is_empty() {
        field(&mut root, b"added6.f", Bytes(vec![0; added6.len() / 18]));
        field(&mut root, b"added6", Bytes(added6));
    }
    if !dropped6.is_empty() {
        field(&mut root, b"dropped6", Bytes(dropped6));
    }
    encode_tree(&Dict(root))
}

pub fn parse_pex_message(data: &[u8]) -> Result<PexMessage> {
    let tree = decode_tree(data, MAX_BENCODE_DEPTH, false, false)?;
    let root = &tree.root;
    if root.as_dict().is_none() {
        return Err(Error::parse("PEX message is not a dictionary"));
    }
    let list = |v4: &[u8], v6: &[u8]| {
        let bytes = |key: &[u8]| root.get(key).and_then(|v| v.as_bytes()).unwrap_or_default();
        let mut peers = unpack_compact_peers(bytes(v4), false);
        peers.extend(unpack_compact_peers(bytes(v6), true));
        peers
    };
    Ok(PexMessage {
        added: list(b"added", b"added6"),
        dropped: list(b"dropped", b"dropped6"),
    })
}

#[derive(Debug, PartialEq, Eq)]
pub struct HolepunchMessage {
    pub kind: u8,
    pub endpoint: Endpoint,
    pub error: u32,
}

pub fn encode_holepunch_message(message: &HolepunchMessage) -> Vec<u8> {
    let mut packet = Vec::with_capacity(24);
    packet.push(message.kind);
    match &message.endpoint.ip {
        IpAddr::V4(bytes) => {
            packet.push(0);
            packet.extend_from_slice(bytes);
        }
        IpAddr::V6(bytes) => {
            packet.push(1);
            packet.extend_from_slice(bytes);
        }
    }
    packet.extend_from_slice(&message.endpoint.port.to_be_bytes());
    packet.extend_from_slice(&message.error.to_be_bytes());
    packet
}

pub fn parse_holepunch_message(data: &[u8]) -> Result<HolepunchMessage> {
    let [kind, family, rest @ ..] = data else {
        return Err(Error::parse("Holepunch message too short"));
    };
    if *kind > 2 {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid holepunch message type",
        ));
    }
    if *family > 1 {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid holepunch address type",
        ));
    }
    let (ip, port, error) = match (*family, rest) {
        (0, [a, b, c, d, p, q, e0, e1, e2, e3]) => {
            (IpAddr::V4([*a, *b, *c, *d]), [*p, *q], [*e0, *e1, *e2, *e3])
        }
        (1, [address @ .., p, q, e0, e1, e2, e3]) if address.len() == 16 => {
            let mut bytes = [0; 16];
            bytes.copy_from_slice(address);
            (IpAddr::V6(bytes), [*p, *q], [*e0, *e1, *e2, *e3])
        }
        _ => return Err(Error::parse("Holepunch message length mismatch")),
    };
    Ok(HolepunchMessage {
        kind: *kind,
        endpoint: Endpoint {
            ip,
            port: u16::from_be_bytes(port),
        },
        error: u32::from_be_bytes(error),
    })
}
