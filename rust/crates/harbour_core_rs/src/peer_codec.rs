use crate::crypto::sha1::sha1_digest;
use crate::error::{Error, ErrorCode, Result};

pub const MAX_WIRE_FRAME_BYTES: u32 = 131_072 + 64;
pub const HANDSHAKE_SIZE: usize = 68;
const PROTOCOL_STR: &[u8; 19] = b"BitTorrent protocol";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum IpAddr {
    V4([u8; 4]),
    V6([u8; 16]),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PeerHandshake {
    pub reserved: [u8; 8],
    pub info_hash: [u8; 20],
    pub peer_id: [u8; 20],
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum WireMessage {
    KeepAlive,
    Choke,
    Unchoke,
    Interested,
    NotInterested,
    Have(u32),
    Bitfield(Vec<u8>),
    Request {
        index: u32,
        begin: u32,
        length: u32,
    },
    Piece {
        index: u32,
        begin: u32,
        block: Vec<u8>,
    },
    Cancel {
        index: u32,
        begin: u32,
        length: u32,
    },
    Port(u16),
    SuggestPiece(u32),
    HaveAll,
    HaveNone,
    RejectRequest {
        index: u32,
        begin: u32,
        length: u32,
    },
    AllowedFast(u32),
    Extended {
        ext_id: u8,
        payload: Vec<u8>,
    },
    HashRequest {
        pieces_root: [u8; 32],
        base_layer: u32,
        index: u32,
        length: u32,
        proof_layers: u32,
    },
    Hashes {
        pieces_root: [u8; 32],
        base_layer: u32,
        index: u32,
        length: u32,
        proof_layers: u32,
        hashes: Vec<[u8; 32]>,
    },
    HashReject {
        pieces_root: [u8; 32],
        base_layer: u32,
        index: u32,
        length: u32,
        proof_layers: u32,
    },
}

fn read_be32(p: &[u8]) -> u32 {
    u32::from_be_bytes([p[0], p[1], p[2], p[3]])
}

fn read_be16(p: &[u8]) -> u16 {
    u16::from_be_bytes([p[0], p[1]])
}

fn simple_msg(id: u8) -> Vec<u8> {
    vec![0, 0, 0, 1, id]
}

#[allow(clippy::too_many_arguments)]
fn push_hash_meta(
    out: &mut Vec<u8>,
    id: u8,
    extra_bytes: u32,
    pieces_root: &[u8; 32],
    base_layer: u32,
    index: u32,
    length: u32,
    proof_layers: u32,
) {
    out.extend_from_slice(&(49u32 + extra_bytes).to_be_bytes());
    out.push(id);
    out.extend_from_slice(pieces_root);
    out.extend_from_slice(&base_layer.to_be_bytes());
    out.extend_from_slice(&index.to_be_bytes());
    out.extend_from_slice(&length.to_be_bytes());
    out.extend_from_slice(&proof_layers.to_be_bytes());
}

pub fn encode_handshake(hs: &PeerHandshake) -> [u8; HANDSHAKE_SIZE] {
    let mut out = [0u8; HANDSHAKE_SIZE];
    out[0] = 19;
    out[1..20].copy_from_slice(PROTOCOL_STR);
    out[20..28].copy_from_slice(&hs.reserved);
    out[28..48].copy_from_slice(&hs.info_hash);
    out[48..68].copy_from_slice(&hs.peer_id);
    out
}

pub fn try_decode_handshake(buffer: &[u8]) -> Result<Option<PeerHandshake>> {
    if buffer.is_empty() {
        return Ok(None);
    }
    if buffer[0] != 19 {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid BitTorrent handshake pstrlen",
        ));
    }
    if buffer.len() < HANDSHAKE_SIZE {
        return Ok(None);
    }
    if &buffer[1..20] != PROTOCOL_STR {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid BitTorrent handshake protocol string",
        ));
    }
    let mut reserved = [0u8; 8];
    let mut info_hash = [0u8; 20];
    let mut peer_id = [0u8; 20];
    reserved.copy_from_slice(&buffer[20..28]);
    info_hash.copy_from_slice(&buffer[28..48]);
    peer_id.copy_from_slice(&buffer[48..68]);
    Ok(Some(PeerHandshake {
        reserved,
        info_hash,
        peer_id,
    }))
}

pub fn encode_wire_message(msg: &WireMessage) -> Vec<u8> {
    match msg {
        WireMessage::KeepAlive => vec![0, 0, 0, 0],
        WireMessage::Choke => simple_msg(0),
        WireMessage::Unchoke => simple_msg(1),
        WireMessage::Interested => simple_msg(2),
        WireMessage::NotInterested => simple_msg(3),
        WireMessage::HaveAll => simple_msg(14),
        WireMessage::HaveNone => simple_msg(15),
        WireMessage::Have(piece) => {
            let mut out = Vec::with_capacity(9);
            out.extend_from_slice(&5u32.to_be_bytes());
            out.push(4);
            out.extend_from_slice(&piece.to_be_bytes());
            out
        }
        WireMessage::SuggestPiece(piece) => {
            let mut out = Vec::with_capacity(9);
            out.extend_from_slice(&5u32.to_be_bytes());
            out.push(13);
            out.extend_from_slice(&piece.to_be_bytes());
            out
        }
        WireMessage::AllowedFast(piece) => {
            let mut out = Vec::with_capacity(9);
            out.extend_from_slice(&5u32.to_be_bytes());
            out.push(17);
            out.extend_from_slice(&piece.to_be_bytes());
            out
        }
        WireMessage::Bitfield(bf) => {
            let mut out = Vec::with_capacity(5 + bf.len());
            out.extend_from_slice(&(1u32 + bf.len() as u32).to_be_bytes());
            out.push(5);
            out.extend_from_slice(bf);
            out
        }
        WireMessage::Request {
            index,
            begin,
            length,
        } => {
            let mut out = Vec::with_capacity(17);
            out.extend_from_slice(&13u32.to_be_bytes());
            out.push(6);
            out.extend_from_slice(&index.to_be_bytes());
            out.extend_from_slice(&begin.to_be_bytes());
            out.extend_from_slice(&length.to_be_bytes());
            out
        }
        WireMessage::Cancel {
            index,
            begin,
            length,
        } => {
            let mut out = Vec::with_capacity(17);
            out.extend_from_slice(&13u32.to_be_bytes());
            out.push(8);
            out.extend_from_slice(&index.to_be_bytes());
            out.extend_from_slice(&begin.to_be_bytes());
            out.extend_from_slice(&length.to_be_bytes());
            out
        }
        WireMessage::RejectRequest {
            index,
            begin,
            length,
        } => {
            let mut out = Vec::with_capacity(17);
            out.extend_from_slice(&13u32.to_be_bytes());
            out.push(16);
            out.extend_from_slice(&index.to_be_bytes());
            out.extend_from_slice(&begin.to_be_bytes());
            out.extend_from_slice(&length.to_be_bytes());
            out
        }
        WireMessage::Piece {
            index,
            begin,
            block,
        } => {
            let mut out = Vec::with_capacity(13 + block.len());
            out.extend_from_slice(&(9u32 + block.len() as u32).to_be_bytes());
            out.push(7);
            out.extend_from_slice(&index.to_be_bytes());
            out.extend_from_slice(&begin.to_be_bytes());
            out.extend_from_slice(block);
            out
        }
        WireMessage::Port(port) => {
            let mut out = Vec::with_capacity(7);
            out.extend_from_slice(&3u32.to_be_bytes());
            out.push(9);
            out.extend_from_slice(&port.to_be_bytes());
            out
        }
        WireMessage::Extended { ext_id, payload } => {
            let mut out = Vec::with_capacity(6 + payload.len());
            out.extend_from_slice(&(2u32 + payload.len() as u32).to_be_bytes());
            out.push(20);
            out.push(*ext_id);
            out.extend_from_slice(payload);
            out
        }
        WireMessage::HashRequest {
            pieces_root,
            base_layer,
            index,
            length,
            proof_layers,
        } => {
            let mut out = Vec::with_capacity(53);
            push_hash_meta(
                &mut out,
                21,
                0,
                pieces_root,
                *base_layer,
                *index,
                *length,
                *proof_layers,
            );
            out
        }
        WireMessage::Hashes {
            pieces_root,
            base_layer,
            index,
            length,
            proof_layers,
            hashes,
        } => {
            let hashes_bytes = hashes.len() * 32;
            let mut out = Vec::with_capacity(53 + hashes_bytes);
            push_hash_meta(
                &mut out,
                22,
                hashes_bytes as u32,
                pieces_root,
                *base_layer,
                *index,
                *length,
                *proof_layers,
            );
            for h in hashes {
                out.extend_from_slice(h);
            }
            out
        }
        WireMessage::HashReject {
            pieces_root,
            base_layer,
            index,
            length,
            proof_layers,
        } => {
            let mut out = Vec::with_capacity(53);
            push_hash_meta(
                &mut out,
                23,
                0,
                pieces_root,
                *base_layer,
                *index,
                *length,
                *proof_layers,
            );
            out
        }
    }
}

pub fn try_decode_wire_message(buffer: &[u8]) -> Result<(Option<WireMessage>, usize)> {
    if buffer.len() < 4 {
        return Ok((None, 0));
    }
    let length = read_be32(&buffer[0..4]);
    if length > MAX_WIRE_FRAME_BYTES {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Wire frame length exceeds maximum",
        ));
    }
    let total = 4 + length as usize;
    if buffer.len() < total {
        return Ok((None, 0));
    }
    if length == 0 {
        return Ok((Some(WireMessage::KeepAlive), total));
    }
    let id = buffer[4];
    let payload = &buffer[5..total];

    let msg = match id {
        0 => {
            if !payload.is_empty() {
                return Err(Error::new(ErrorCode::ProtocolError, "Invalid Choke length"));
            }
            Some(WireMessage::Choke)
        }
        1 => {
            if !payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Unchoke length",
                ));
            }
            Some(WireMessage::Unchoke)
        }
        2 => {
            if !payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Interested length",
                ));
            }
            Some(WireMessage::Interested)
        }
        3 => {
            if !payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid NotInterested length",
                ));
            }
            Some(WireMessage::NotInterested)
        }
        4 => {
            if payload.len() != 4 {
                return Err(Error::new(ErrorCode::ProtocolError, "Invalid Have length"));
            }
            Some(WireMessage::Have(read_be32(&payload[0..4])))
        }
        5 => Some(WireMessage::Bitfield(payload.to_vec())),
        6 => {
            if payload.len() != 12 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Request length",
                ));
            }
            Some(WireMessage::Request {
                index: read_be32(&payload[0..4]),
                begin: read_be32(&payload[4..8]),
                length: read_be32(&payload[8..12]),
            })
        }
        7 => {
            if payload.len() < 8 {
                return Err(Error::new(ErrorCode::ProtocolError, "Invalid Piece length"));
            }
            Some(WireMessage::Piece {
                index: read_be32(&payload[0..4]),
                begin: read_be32(&payload[4..8]),
                block: payload[8..].to_vec(),
            })
        }
        8 => {
            if payload.len() != 12 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Cancel length",
                ));
            }
            Some(WireMessage::Cancel {
                index: read_be32(&payload[0..4]),
                begin: read_be32(&payload[4..8]),
                length: read_be32(&payload[8..12]),
            })
        }
        9 => {
            if payload.len() != 2 {
                return Err(Error::new(ErrorCode::ProtocolError, "Invalid Port length"));
            }
            Some(WireMessage::Port(read_be16(&payload[0..2])))
        }
        13 => {
            if payload.len() != 4 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid SuggestPiece length",
                ));
            }
            Some(WireMessage::SuggestPiece(read_be32(&payload[0..4])))
        }
        14 => {
            if !payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid HaveAll length",
                ));
            }
            Some(WireMessage::HaveAll)
        }
        15 => {
            if !payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid HaveNone length",
                ));
            }
            Some(WireMessage::HaveNone)
        }
        16 => {
            if payload.len() != 12 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid RejectRequest length",
                ));
            }
            Some(WireMessage::RejectRequest {
                index: read_be32(&payload[0..4]),
                begin: read_be32(&payload[4..8]),
                length: read_be32(&payload[8..12]),
            })
        }
        17 => {
            if payload.len() != 4 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid AllowedFast length",
                ));
            }
            Some(WireMessage::AllowedFast(read_be32(&payload[0..4])))
        }
        20 => {
            if payload.is_empty() {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Extended length",
                ));
            }
            Some(WireMessage::Extended {
                ext_id: payload[0],
                payload: payload[1..].to_vec(),
            })
        }
        21 => {
            if payload.len() != 48 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid HashRequest length",
                ));
            }
            let mut pieces_root = [0u8; 32];
            pieces_root.copy_from_slice(&payload[0..32]);
            let length = read_be32(&payload[40..44]);
            if length == 0 || length > 512 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid HashRequest block count",
                ));
            }
            Some(WireMessage::HashRequest {
                pieces_root,
                base_layer: read_be32(&payload[32..36]),
                index: read_be32(&payload[36..40]),
                length,
                proof_layers: read_be32(&payload[44..48]),
            })
        }
        22 => {
            if payload.len() < 48 || !(payload.len() - 48).is_multiple_of(32) {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid Hashes length",
                ));
            }
            let mut pieces_root = [0u8; 32];
            pieces_root.copy_from_slice(&payload[0..32]);
            let length = read_be32(&payload[40..44]);
            let n = (payload.len() - 48) / 32;
            if length == 0 || length > 512 || n < length as usize {
                return Err(Error::new(ErrorCode::ProtocolError, "Invalid Hashes count"));
            }
            let hashes: Vec<[u8; 32]> = payload[48..].as_chunks::<32>().0.to_vec();
            Some(WireMessage::Hashes {
                pieces_root,
                base_layer: read_be32(&payload[32..36]),
                index: read_be32(&payload[36..40]),
                length,
                proof_layers: read_be32(&payload[44..48]),
                hashes,
            })
        }
        23 => {
            if payload.len() != 48 {
                return Err(Error::new(
                    ErrorCode::ProtocolError,
                    "Invalid HashReject length",
                ));
            }
            let mut pieces_root = [0u8; 32];
            pieces_root.copy_from_slice(&payload[0..32]);
            Some(WireMessage::HashReject {
                pieces_root,
                base_layer: read_be32(&payload[32..36]),
                index: read_be32(&payload[36..40]),
                length: read_be32(&payload[40..44]),
                proof_layers: read_be32(&payload[44..48]),
            })
        }
        _ => None,
    };

    Ok((msg, total))
}

pub fn validate_bitfield(bitfield: &[u8], piece_count: u32) -> bool {
    let expected_bytes = (piece_count as usize).div_ceil(8);
    if bitfield.len() != expected_bytes {
        return false;
    }
    if piece_count == 0 || bitfield.is_empty() {
        return true;
    }
    let rem = piece_count % 8;
    if rem != 0 {
        let spare_mask = (1u8 << (8 - rem)) - 1;
        if (bitfield[bitfield.len() - 1] & spare_mask) != 0 {
            return false;
        }
    }
    true
}

pub fn generate_allowed_fast_set(
    peer_ip: IpAddr,
    info_hash: &[u8; 20],
    piece_count: u32,
    max_count: u32,
) -> Vec<u32> {
    let mut out = Vec::new();
    if piece_count == 0 || max_count == 0 {
        return out;
    }
    let target = piece_count.min(max_count) as usize;
    out.reserve(target);

    let mut x = Vec::with_capacity(28);
    match peer_ip {
        IpAddr::V4(v4) => x.extend_from_slice(&[v4[0], v4[1], v4[2], 0]),
        IpAddr::V6(v6) => x.extend_from_slice(&v6[0..8]),
    }
    x.extend_from_slice(info_hash);

    let mut hash = sha1_digest(&x);
    for _ in 0..1000 {
        if out.len() >= target {
            break;
        }
        for i in 0..5 {
            if out.len() >= target {
                break;
            }
            let val = read_be32(&hash[i * 4..i * 4 + 4]);
            let idx = val % piece_count;
            if !out.contains(&idx) {
                out.push(idx);
            }
        }
        if out.len() < target {
            hash = sha1_digest(&hash);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trips_handshake_and_messages() {
        let hs = PeerHandshake {
            reserved: [0, 0, 0, 0, 0, 0x10, 0, 0x15],
            info_hash: [0xAB; 20],
            peer_id: [0xCD; 20],
        };
        let raw = encode_handshake(&hs);
        assert_eq!(try_decode_handshake(&raw).unwrap(), Some(hs));
        assert_eq!(try_decode_handshake(&raw[..10]).unwrap(), None);

        let msgs = [
            WireMessage::KeepAlive,
            WireMessage::Choke,
            WireMessage::Have(42),
            WireMessage::Request {
                index: 1,
                begin: 16384,
                length: 16384,
            },
            WireMessage::Piece {
                index: 2,
                begin: 0,
                block: vec![1, 2, 3, 4],
            },
            WireMessage::Hashes {
                pieces_root: [0x42; 32],
                base_layer: 0,
                index: 0,
                length: 2,
                proof_layers: 0,
                hashes: vec![[0x11; 32], [0x22; 32]],
            },
        ];
        for m in &msgs {
            let enc = encode_wire_message(m);
            let (dec, consumed) = try_decode_wire_message(&enc).unwrap();
            assert_eq!(consumed, enc.len());
            assert_eq!(dec.as_ref(), Some(m));
        }
    }

    #[test]
    fn validates_bitfield_spare_bits() {
        assert!(validate_bitfield(&[0b1111_1000], 5));
        assert!(!validate_bitfield(&[0b1111_1001], 5));
        assert!(!validate_bitfield(&[0xFF, 0xFF], 5));
    }
}
