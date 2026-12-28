use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::bencode::{BencodeTag, FlatNode, decode, encode};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, slice_from_raw, status_from_code, write_error,
    write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourBencodeNode {
    pub tag: u8,
    pub int_val: i64,
    pub offset: usize,
    pub len: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourBencodeDecodeResult {
    pub nodes: *mut HarbourBencodeNode,
    pub nodes_len: usize,
    pub nodes_cap: usize,
    pub consumed: usize,
    pub has_raw_info: bool,
    pub raw_info_offset: usize,
    pub raw_info_len: usize,
}

impl HarbourBencodeDecodeResult {
    const fn empty() -> Self {
        Self {
            nodes: std::ptr::null_mut(),
            nodes_len: 0,
            nodes_cap: 0,
            consumed: 0,
            has_raw_info: false,
            raw_info_offset: 0,
            raw_info_len: 0,
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_bencode_result(res: HarbourBencodeDecodeResult) {
    if !res.nodes.is_null() && res.nodes_cap > 0 {
        unsafe {
            drop(Vec::from_raw_parts(res.nodes, res.nodes_len, res.nodes_cap));
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_bencode_decode(
    input: *const u8,
    input_len: usize,
    max_depth: usize,
    allow_trailing: bool,
    track_top_info: bool,
    out_result: *mut HarbourBencodeDecodeResult,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_result.is_null() {
            return Err(Error::invalid_argument("out_result pointer is null"));
        }
        unsafe {
            *out_result = HarbourBencodeDecodeResult::empty();
        }
        let Some(slice) = (unsafe { slice_from_raw(input, input_len) }) else {
            return Err(Error::invalid_argument("input pointer is null"));
        };
        let decoded = decode(slice, max_depth, allow_trailing, track_top_info)?;
        let ffi_nodes: Vec<HarbourBencodeNode> = decoded
            .nodes
            .into_iter()
            .map(|n| HarbourBencodeNode {
                tag: n.tag as u8,
                int_val: n.int_val,
                offset: n.offset,
                len: n.len,
            })
            .collect();
        let mut nodes_md = ManuallyDrop::new(ffi_nodes);
        let (has_raw_info, raw_info_offset, raw_info_len) = match decoded.raw_info {
            Some((off, len)) => (true, off, len),
            None => (false, 0, 0),
        };
        unsafe {
            *out_result = HarbourBencodeDecodeResult {
                nodes: nodes_md.as_mut_ptr(),
                nodes_len: nodes_md.len(),
                nodes_cap: nodes_md.capacity(),
                consumed: decoded.consumed,
                has_raw_info,
                raw_info_offset,
                raw_info_len,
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

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_bencode_encode(
    nodes: *const HarbourBencodeNode,
    nodes_len: usize,
    byte_slab: *const u8,
    byte_slab_len: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return Err(Error::invalid_argument("out_bytes pointer is null"));
        }
        unsafe {
            *out_bytes = HarbourFfiBytes::empty();
        }
        let Some(raw_nodes) = (unsafe { slice_from_raw(nodes, nodes_len) }) else {
            return Err(Error::invalid_argument("nodes pointer is null"));
        };
        let Some(slab) = (unsafe { slice_from_raw(byte_slab, byte_slab_len) }) else {
            return Err(Error::invalid_argument("byte_slab pointer is null"));
        };
        let mut core_nodes = Vec::with_capacity(raw_nodes.len());
        for n in raw_nodes {
            let tag = match n.tag {
                0 => BencodeTag::Int,
                1 => BencodeTag::Bytes,
                2 => BencodeTag::List,
                3 => BencodeTag::Dict,
                _ => return Err(Error::invalid_argument("Invalid Bencode node tag")),
            };
            core_nodes.push(FlatNode {
                tag,
                int_val: n.int_val,
                offset: n.offset,
                len: n.len,
            });
        }
        let encoded = encode(&core_nodes, slab)?;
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
