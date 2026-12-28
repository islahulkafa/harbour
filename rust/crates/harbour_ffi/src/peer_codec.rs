use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::peer_codec::{
    PeerHandshake, WireMessage, encode_handshake, encode_wire_message, generate_allowed_fast_set,
    try_decode_handshake, try_decode_wire_message, validate_bitfield,
};

use crate::{
    HarbourFfiBytes, HarbourFfiLimbs, HarbourFfiStatus, HarbourIpAddr, harbour_rs_free_bytes,
    slice_from_raw, status_from_code, write_error, write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourPeerHandshake {
    pub reserved: [u8; 8],
    pub info_hash: [u8; 20],
    pub peer_id: [u8; 20],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourWireMessage {
    pub tag: u8,
    pub ext_id: u8,
    pub listen_port: u16,
    pub piece_index: u32,
    pub index: u32,
    pub begin: u32,
    pub length: u32,
    pub base_layer: u32,
    pub proof_layers: u32,
    pub pieces_root: [u8; 32],
    pub payload: HarbourFfiBytes,
}

impl HarbourWireMessage {
    const fn empty() -> Self {
        Self {
            tag: 0,
            ext_id: 0,
            listen_port: 0,
            piece_index: 0,
            index: 0,
            begin: 0,
            length: 0,
            base_layer: 0,
            proof_layers: 0,
            pieces_root: [0u8; 32],
            payload: HarbourFfiBytes::empty(),
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_wire_message(msg: HarbourWireMessage) {
    unsafe {
        harbour_rs_free_bytes(msg.payload);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_encode_handshake(
    hs: *const HarbourPeerHandshake,
    out: *mut u8,
) {
    if hs.is_null() || out.is_null() {
        return;
    }
    let h = unsafe { &*hs };
    let encoded = encode_handshake(&PeerHandshake {
        reserved: h.reserved,
        info_hash: h.info_hash,
        peer_id: h.peer_id,
    });
    unsafe {
        std::ptr::copy_nonoverlapping(encoded.as_ptr(), out, 68);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_try_decode_handshake(
    buffer: *const u8,
    buffer_len: usize,
    out_complete: *mut bool,
    out_hs: *mut HarbourPeerHandshake,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_complete.is_null() || out_hs.is_null() {
            return Err(Error::invalid_argument("null output pointer"));
        }
        unsafe {
            *out_complete = false;
        }
        let Some(slice) = (unsafe { slice_from_raw(buffer, buffer_len) }) else {
            return Err(Error::invalid_argument("buffer pointer is null"));
        };
        if let Some(hs) = try_decode_handshake(slice)? {
            unsafe {
                *out_complete = true;
                *out_hs = HarbourPeerHandshake {
                    reserved: hs.reserved,
                    info_hash: hs.info_hash,
                    peer_id: hs.peer_id,
                };
            }
        }
        Ok(())
    }));

    match result {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
        Ok(Err(err)) => {
            unsafe {
                write_error(out_error, &err);
            }
            status_from_code(err.code)
        }
        Err(_) => {
            unsafe {
                write_panic_error(out_error);
            }
            HarbourFfiStatus::InternalFault
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_encode_message(
    msg: *const HarbourWireMessage,
    payload_data: *const u8,
    payload_len: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if msg.is_null() || out_bytes.is_null() {
            return Err(Error::invalid_argument("null pointer"));
        }
        unsafe {
            *out_bytes = HarbourFfiBytes::empty();
        }
        let m = unsafe { &*msg };
        let Some(payload) = (unsafe { slice_from_raw(payload_data, payload_len) }) else {
            return Err(Error::invalid_argument("payload pointer is null"));
        };
        let wire = match m.tag {
            0 => WireMessage::KeepAlive,
            1 => WireMessage::Choke,
            2 => WireMessage::Unchoke,
            3 => WireMessage::Interested,
            4 => WireMessage::NotInterested,
            5 => WireMessage::Have(m.piece_index),
            6 => WireMessage::Bitfield(payload.to_vec()),
            7 => WireMessage::Request {
                index: m.index,
                begin: m.begin,
                length: m.length,
            },
            8 => WireMessage::Piece {
                index: m.index,
                begin: m.begin,
                block: payload.to_vec(),
            },
            9 => WireMessage::Cancel {
                index: m.index,
                begin: m.begin,
                length: m.length,
            },
            10 => WireMessage::Port(m.listen_port),
            11 => WireMessage::SuggestPiece(m.piece_index),
            12 => WireMessage::HaveAll,
            13 => WireMessage::HaveNone,
            14 => WireMessage::RejectRequest {
                index: m.index,
                begin: m.begin,
                length: m.length,
            },
            15 => WireMessage::AllowedFast(m.piece_index),
            16 => WireMessage::Extended {
                ext_id: m.ext_id,
                payload: payload.to_vec(),
            },
            17 => WireMessage::HashRequest {
                pieces_root: m.pieces_root,
                base_layer: m.base_layer,
                index: m.index,
                length: m.length,
                proof_layers: m.proof_layers,
            },
            18 => {
                if !payload.len().is_multiple_of(32) {
                    return Err(Error::invalid_argument(
                        "Hashes payload length must be multiple of 32",
                    ));
                }
                WireMessage::Hashes {
                    pieces_root: m.pieces_root,
                    base_layer: m.base_layer,
                    index: m.index,
                    length: m.length,
                    proof_layers: m.proof_layers,
                    hashes: payload.as_chunks::<32>().0.to_vec(),
                }
            }
            19 => WireMessage::HashReject {
                pieces_root: m.pieces_root,
                base_layer: m.base_layer,
                index: m.index,
                length: m.length,
                proof_layers: m.proof_layers,
            },
            _ => return Err(Error::invalid_argument("Invalid wire message tag")),
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(encode_wire_message(&wire));
        }
        Ok(())
    }));

    match result {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
        Ok(Err(err)) => {
            unsafe {
                write_error(out_error, &err);
            }
            status_from_code(err.code)
        }
        Err(_) => {
            unsafe {
                write_panic_error(out_error);
            }
            HarbourFfiStatus::InternalFault
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_try_decode_message(
    buffer: *const u8,
    buffer_len: usize,
    out_consumed: *mut usize,
    out_has_msg: *mut bool,
    out_msg: *mut HarbourWireMessage,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_consumed.is_null() || out_has_msg.is_null() || out_msg.is_null() {
            return Err(Error::invalid_argument("null output pointer"));
        }
        unsafe {
            *out_consumed = 0;
            *out_has_msg = false;
            *out_msg = HarbourWireMessage::empty();
        }
        let Some(slice) = (unsafe { slice_from_raw(buffer, buffer_len) }) else {
            return Err(Error::invalid_argument("buffer pointer is null"));
        };
        let (maybe_msg, consumed) = try_decode_wire_message(slice)?;
        unsafe {
            *out_consumed = consumed;
        }
        let Some(msg) = maybe_msg else {
            return Ok(());
        };
        let mut out = HarbourWireMessage::empty();
        match msg {
            WireMessage::KeepAlive => out.tag = 0,
            WireMessage::Choke => out.tag = 1,
            WireMessage::Unchoke => out.tag = 2,
            WireMessage::Interested => out.tag = 3,
            WireMessage::NotInterested => out.tag = 4,
            WireMessage::Have(p) => {
                out.tag = 5;
                out.piece_index = p;
            }
            WireMessage::Bitfield(bf) => {
                out.tag = 6;
                out.payload = HarbourFfiBytes::from_vec(bf);
            }
            WireMessage::Request {
                index,
                begin,
                length,
            } => {
                out.tag = 7;
                out.index = index;
                out.begin = begin;
                out.length = length;
            }
            WireMessage::Piece {
                index,
                begin,
                block,
            } => {
                out.tag = 8;
                out.index = index;
                out.begin = begin;
                out.payload = HarbourFfiBytes::from_vec(block);
            }
            WireMessage::Cancel {
                index,
                begin,
                length,
            } => {
                out.tag = 9;
                out.index = index;
                out.begin = begin;
                out.length = length;
            }
            WireMessage::Port(p) => {
                out.tag = 10;
                out.listen_port = p;
            }
            WireMessage::SuggestPiece(p) => {
                out.tag = 11;
                out.piece_index = p;
            }
            WireMessage::HaveAll => out.tag = 12,
            WireMessage::HaveNone => out.tag = 13,
            WireMessage::RejectRequest {
                index,
                begin,
                length,
            } => {
                out.tag = 14;
                out.index = index;
                out.begin = begin;
                out.length = length;
            }
            WireMessage::AllowedFast(p) => {
                out.tag = 15;
                out.piece_index = p;
            }
            WireMessage::Extended { ext_id, payload } => {
                out.tag = 16;
                out.ext_id = ext_id;
                out.payload = HarbourFfiBytes::from_vec(payload);
            }
            WireMessage::HashRequest {
                pieces_root,
                base_layer,
                index,
                length,
                proof_layers,
            } => {
                out.tag = 17;
                out.pieces_root = pieces_root;
                out.base_layer = base_layer;
                out.index = index;
                out.length = length;
                out.proof_layers = proof_layers;
            }
            WireMessage::Hashes {
                pieces_root,
                base_layer,
                index,
                length,
                proof_layers,
                hashes,
            } => {
                out.tag = 18;
                out.pieces_root = pieces_root;
                out.base_layer = base_layer;
                out.index = index;
                out.length = length;
                out.proof_layers = proof_layers;
                let mut flat = Vec::with_capacity(hashes.len() * 32);
                for h in hashes {
                    flat.extend_from_slice(&h);
                }
                out.payload = HarbourFfiBytes::from_vec(flat);
            }
            WireMessage::HashReject {
                pieces_root,
                base_layer,
                index,
                length,
                proof_layers,
            } => {
                out.tag = 19;
                out.pieces_root = pieces_root;
                out.base_layer = base_layer;
                out.index = index;
                out.length = length;
                out.proof_layers = proof_layers;
            }
        }
        unsafe {
            *out_has_msg = true;
            *out_msg = out;
        }
        Ok(())
    }));

    match result {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
        Ok(Err(err)) => {
            unsafe {
                write_error(out_error, &err);
            }
            status_from_code(err.code)
        }
        Err(_) => {
            unsafe {
                write_panic_error(out_error);
            }
            HarbourFfiStatus::InternalFault
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_validate_bitfield(
    bitfield: *const u8,
    bitfield_len: usize,
    piece_count: u32,
) -> bool {
    let Some(slice) = (unsafe { slice_from_raw(bitfield, bitfield_len) }) else {
        return false;
    };
    validate_bitfield(slice, piece_count)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_allowed_fast_set(
    peer_ip: *const HarbourIpAddr,
    info_hash: *const u8,
    piece_count: u32,
    max_count: u32,
    out: *mut HarbourFfiLimbs,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if peer_ip.is_null() || info_hash.is_null() || out.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let ip = unsafe { (*peer_ip).to_core() };
        let mut ih = [0u8; 20];
        unsafe {
            std::ptr::copy_nonoverlapping(info_hash, ih.as_mut_ptr(), 20);
        }
        let set = generate_allowed_fast_set(ip, &ih, piece_count, max_count);
        unsafe {
            *out = HarbourFfiLimbs::from_vec(set);
        }
        HarbourFfiStatus::Ok
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}
