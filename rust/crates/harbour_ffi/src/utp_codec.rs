use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::utp_codec::{
    UtpHeader, decode_utp_packet, encode_utp_packet, is_likely_utp_packet,
};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, slice_from_raw, status_from_code, write_error,
    write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourUtpHeader {
    pub pkt_type: u8,
    pub version: u8,
    pub extension: u8,
    pub connection_id: u16,
    pub timestamp_us: u32,
    pub timestamp_diff_us: u32,
    pub wnd_size: u32,
    pub seq_nr: u16,
    pub ack_nr: u16,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourUtpDecodedPacket {
    pub header: HarbourUtpHeader,
    pub sack_bitmask: HarbourFfiBytes,
    pub payload_offset: usize,
    pub payload_len: usize,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_utp_is_likely(data: *const u8, len: usize) -> bool {
    let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
        return false;
    };
    is_likely_utp_packet(slice)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_utp_encode(
    header: *const HarbourUtpHeader,
    sack: *const u8,
    sack_len: usize,
    payload: *const u8,
    payload_len: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if header.is_null() || out_bytes.is_null() {
            return Err(Error::invalid_argument("null pointer"));
        }
        unsafe {
            *out_bytes = HarbourFfiBytes::empty();
        }
        let h = unsafe { &*header };
        let Some(sack_slice) = (unsafe { slice_from_raw(sack, sack_len) }) else {
            return Err(Error::invalid_argument("sack pointer is null"));
        };
        let Some(payload_slice) = (unsafe { slice_from_raw(payload, payload_len) }) else {
            return Err(Error::invalid_argument("payload pointer is null"));
        };
        let encoded = encode_utp_packet(
            &UtpHeader {
                pkt_type: h.pkt_type,
                version: h.version,
                extension: h.extension,
                connection_id: h.connection_id,
                timestamp_us: h.timestamp_us,
                timestamp_diff_us: h.timestamp_diff_us,
                wnd_size: h.wnd_size,
                seq_nr: h.seq_nr,
                ack_nr: h.ack_nr,
            },
            sack_slice,
            payload_slice,
        );
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(encoded);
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
pub unsafe extern "C" fn harbour_rs_utp_decode(
    data: *const u8,
    len: usize,
    out_packet: *mut HarbourUtpDecodedPacket,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_packet.is_null() {
            return Err(Error::invalid_argument("out_packet pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
            return Err(Error::invalid_argument("data pointer is null"));
        };
        let decoded = decode_utp_packet(slice)?;
        unsafe {
            *out_packet = HarbourUtpDecodedPacket {
                header: HarbourUtpHeader {
                    pkt_type: decoded.header.pkt_type,
                    version: decoded.header.version,
                    extension: decoded.header.extension,
                    connection_id: decoded.header.connection_id,
                    timestamp_us: decoded.header.timestamp_us,
                    timestamp_diff_us: decoded.header.timestamp_diff_us,
                    wnd_size: decoded.header.wnd_size,
                    seq_nr: decoded.header.seq_nr,
                    ack_nr: decoded.header.ack_nr,
                },
                sack_bitmask: HarbourFfiBytes::from_vec(decoded.sack_bitmask),
                payload_offset: decoded.payload_offset,
                payload_len: decoded.payload_len,
            };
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
