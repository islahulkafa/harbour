use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::crypto::bigint;
use harbour_core_rs::crypto::merkle;
use harbour_core_rs::crypto::rc4::Rc4State;
use harbour_core_rs::crypto::sha1::{Sha1State, sha1_digest};
use harbour_core_rs::crypto::sha256::{Sha256Hash, Sha256State, sha256_digest};

use crate::{
    HarbourFfiBytes, HarbourFfiLimbs, HarbourFfiStatus, slice_from_raw, slice_from_raw_mut,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourSha1State {
    pub state: [u32; 5],
    pub buffer: [u8; 64],
    pub total_bits: u64,
    pub buffer_used: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourSha256State {
    pub state: [u32; 8],
    pub buffer: [u8; 64],
    pub total_bits: u64,
    pub buffer_used: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourRc4State {
    pub sbox: [u8; 256],
    pub i: u8,
    pub j: u8,
}

fn hashes_to_bytes(hashes: Vec<Sha256Hash>) -> Vec<u8> {
    let mut out = Vec::with_capacity(hashes.len() * 32);
    for h in hashes {
        out.extend_from_slice(&h);
    }
    out
}

unsafe fn bytes_to_hashes(ptr: *const u8, count: usize) -> Option<Vec<Sha256Hash>> {
    if count == 0 {
        return Some(Vec::new());
    }
    let byte_len = count.checked_mul(32)?;
    let slice = unsafe { slice_from_raw(ptr, byte_len) }?;
    let mut out = Vec::with_capacity(count);
    for chunk in slice.as_chunks::<32>().0 {
        out.push(*chunk);
    }
    Some(out)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha1_init(st: *mut HarbourSha1State) {
    if st.is_null() {
        return;
    }
    let s = Sha1State::new();
    unsafe {
        *st = HarbourSha1State {
            state: s.state,
            buffer: s.buffer,
            total_bits: s.total_bits,
            buffer_used: s.buffer_used,
        };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha1_update(
    st: *mut HarbourSha1State,
    data: *const u8,
    len: usize,
) {
    if st.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
        return;
    };
    let cur = unsafe { &mut *st };
    let mut inner = Sha1State {
        state: cur.state,
        buffer: cur.buffer,
        total_bits: cur.total_bits,
        buffer_used: cur.buffer_used,
    };
    inner.update(slice);
    cur.state = inner.state;
    cur.buffer = inner.buffer;
    cur.total_bits = inner.total_bits;
    cur.buffer_used = inner.buffer_used;
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha1_finalize(st: *mut HarbourSha1State, out_digest: *mut u8) {
    if st.is_null() || out_digest.is_null() {
        return;
    }
    let cur = unsafe { &mut *st };
    let mut inner = Sha1State {
        state: cur.state,
        buffer: cur.buffer,
        total_bits: cur.total_bits,
        buffer_used: cur.buffer_used,
    };
    let digest = inner.finalize();
    cur.state = inner.state;
    cur.buffer = inner.buffer;
    cur.total_bits = inner.total_bits;
    cur.buffer_used = inner.buffer_used;
    unsafe {
        std::ptr::copy_nonoverlapping(digest.as_ptr(), out_digest, 20);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha1_digest(data: *const u8, len: usize, out_digest: *mut u8) {
    if out_digest.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
        return;
    };
    let digest = sha1_digest(slice);
    unsafe {
        std::ptr::copy_nonoverlapping(digest.as_ptr(), out_digest, 20);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha256_init(st: *mut HarbourSha256State) {
    if st.is_null() {
        return;
    }
    let s = Sha256State::new();
    unsafe {
        *st = HarbourSha256State {
            state: s.state,
            buffer: s.buffer,
            total_bits: s.total_bits,
            buffer_used: s.buffer_used,
        };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha256_update(
    st: *mut HarbourSha256State,
    data: *const u8,
    len: usize,
) {
    if st.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
        return;
    };
    let cur = unsafe { &mut *st };
    let mut inner = Sha256State {
        state: cur.state,
        buffer: cur.buffer,
        total_bits: cur.total_bits,
        buffer_used: cur.buffer_used,
    };
    inner.update(slice);
    cur.state = inner.state;
    cur.buffer = inner.buffer;
    cur.total_bits = inner.total_bits;
    cur.buffer_used = inner.buffer_used;
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha256_finalize(
    st: *mut HarbourSha256State,
    out_digest: *mut u8,
) {
    if st.is_null() || out_digest.is_null() {
        return;
    }
    let cur = unsafe { &mut *st };
    let mut inner = Sha256State {
        state: cur.state,
        buffer: cur.buffer,
        total_bits: cur.total_bits,
        buffer_used: cur.buffer_used,
    };
    let digest = inner.finalize();
    cur.state = inner.state;
    cur.buffer = inner.buffer;
    cur.total_bits = inner.total_bits;
    cur.buffer_used = inner.buffer_used;
    unsafe {
        std::ptr::copy_nonoverlapping(digest.as_ptr(), out_digest, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_sha256_digest(
    data: *const u8,
    len: usize,
    out_digest: *mut u8,
) {
    if out_digest.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
        return;
    };
    let digest = sha256_digest(slice);
    unsafe {
        std::ptr::copy_nonoverlapping(digest.as_ptr(), out_digest, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_zero_hash(height: u32, out_hash: *mut u8) {
    if out_hash.is_null() {
        return;
    }
    let h = merkle::zero_hash(height);
    unsafe {
        std::ptr::copy_nonoverlapping(h.as_ptr(), out_hash, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_hash_pair(
    left: *const u8,
    right: *const u8,
    out_hash: *mut u8,
) {
    if left.is_null() || right.is_null() || out_hash.is_null() {
        return;
    }
    let mut l = [0u8; 32];
    let mut r = [0u8; 32];
    unsafe {
        std::ptr::copy_nonoverlapping(left, l.as_mut_ptr(), 32);
        std::ptr::copy_nonoverlapping(right, r.as_mut_ptr(), 32);
    }
    let h = merkle::hash_pair(&l, &r);
    unsafe {
        std::ptr::copy_nonoverlapping(h.as_ptr(), out_hash, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_compute_block_hashes(
    piece_data: *const u8,
    piece_len: usize,
    out_hashes_32n: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if out_hashes_32n.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        unsafe {
            *out_hashes_32n = HarbourFfiBytes::empty();
        }
        let Some(slice) = (unsafe { slice_from_raw(piece_data, piece_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let bytes = hashes_to_bytes(merkle::compute_block_hashes(slice));
        unsafe {
            *out_hashes_32n = HarbourFfiBytes::from_vec(bytes);
        }
        HarbourFfiStatus::Ok
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_compute_piece_root(
    piece_data: *const u8,
    piece_len: usize,
    piece_length: u32,
    pad_to_piece_length: bool,
    out_root: *mut u8,
) {
    if out_root.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(piece_data, piece_len) }) else {
        return;
    };
    let root = merkle::compute_piece_root(slice, piece_length, pad_to_piece_length);
    unsafe {
        std::ptr::copy_nonoverlapping(root.as_ptr(), out_root, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_compute_piece_root_from_blocks(
    block_hashes: *const u8,
    block_count: usize,
    piece_length: u32,
    pad_to_piece_length: bool,
    out_root: *mut u8,
) {
    if out_root.is_null() {
        return;
    }
    let Some(hashes) = (unsafe { bytes_to_hashes(block_hashes, block_count) }) else {
        return;
    };
    let root = merkle::compute_piece_root_from_blocks(&hashes, piece_length, pad_to_piece_length);
    unsafe {
        std::ptr::copy_nonoverlapping(root.as_ptr(), out_root, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_compute_file_root(
    piece_hashes: *const u8,
    piece_count: usize,
    piece_length: u32,
    out_root: *mut u8,
) {
    if out_root.is_null() {
        return;
    }
    let Some(hashes) = (unsafe { bytes_to_hashes(piece_hashes, piece_count) }) else {
        return;
    };
    let root = merkle::compute_file_root_from_piece_layer(&hashes, piece_length);
    unsafe {
        std::ptr::copy_nonoverlapping(root.as_ptr(), out_root, 32);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_build_uncle_proof(
    base_nodes: *const u8,
    base_count: usize,
    base_height: u32,
    index: u32,
    length: u32,
    proof_layers: u32,
    out_uncles_32n: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if out_uncles_32n.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        unsafe {
            *out_uncles_32n = HarbourFfiBytes::empty();
        }
        let Some(nodes) = (unsafe { bytes_to_hashes(base_nodes, base_count) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let uncles = merkle::build_uncle_proof(&nodes, base_height, index, length, proof_layers);
        unsafe {
            *out_uncles_32n = HarbourFfiBytes::from_vec(hashes_to_bytes(uncles));
        }
        HarbourFfiStatus::Ok
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_merkle_verify_proof(
    expected_root: *const u8,
    base_height: u32,
    index: u32,
    hashes: *const u8,
    hash_count: usize,
    uncles: *const u8,
    uncle_count: usize,
) -> bool {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if expected_root.is_null() {
            return false;
        }
        let mut root = [0u8; 32];
        unsafe {
            std::ptr::copy_nonoverlapping(expected_root, root.as_mut_ptr(), 32);
        }
        let Some(h) = (unsafe { bytes_to_hashes(hashes, hash_count) }) else {
            return false;
        };
        let Some(u) = (unsafe { bytes_to_hashes(uncles, uncle_count) }) else {
            return false;
        };
        merkle::verify_merkle_proof(&root, base_height, index, &h, &u)
    }));
    res.unwrap_or(false)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_rc4_init(
    st: *mut HarbourRc4State,
    key: *const u8,
    key_len: usize,
) {
    if st.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw(key, key_len) }) else {
        return;
    };
    let inner = Rc4State::new(slice);
    unsafe {
        *st = HarbourRc4State {
            sbox: inner.sbox,
            i: inner.i,
            j: inner.j,
        };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_rc4_discard(st: *mut HarbourRc4State, count: usize) {
    if st.is_null() {
        return;
    }
    let cur = unsafe { &mut *st };
    let mut inner = Rc4State {
        sbox: cur.sbox,
        i: cur.i,
        j: cur.j,
    };
    inner.discard(count);
    cur.sbox = inner.sbox;
    cur.i = inner.i;
    cur.j = inner.j;
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_rc4_apply(st: *mut HarbourRc4State, data: *mut u8, len: usize) {
    if st.is_null() {
        return;
    }
    let Some(slice) = (unsafe { slice_from_raw_mut(data, len) }) else {
        return;
    };
    let cur = unsafe { &mut *st };
    let mut inner = Rc4State {
        sbox: cur.sbox,
        i: cur.i,
        j: cur.j,
    };
    inner.apply_in_place(slice);
    cur.sbox = inner.sbox;
    cur.i = inner.i;
    cur.j = inner.j;
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_bigint_multiply(
    lhs: *const u32,
    lhs_len: usize,
    rhs: *const u32,
    rhs_len: usize,
    out: *mut HarbourFfiLimbs,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if out.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        unsafe {
            *out = HarbourFfiLimbs::empty();
        }
        let Some(a) = (unsafe { slice_from_raw(lhs, lhs_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(b) = (unsafe { slice_from_raw(rhs, rhs_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out = HarbourFfiLimbs::from_vec(bigint::multiply(a, b));
        }
        HarbourFfiStatus::Ok
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_bigint_modulo(
    dividend: *const u32,
    dividend_len: usize,
    divisor: *const u32,
    divisor_len: usize,
    out: *mut HarbourFfiLimbs,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if out.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        unsafe {
            *out = HarbourFfiLimbs::empty();
        }
        let Some(a) = (unsafe { slice_from_raw(dividend, dividend_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(b) = (unsafe { slice_from_raw(divisor, divisor_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        match bigint::modulo(a, b) {
            Ok(v) => {
                unsafe {
                    *out = HarbourFfiLimbs::from_vec(v);
                }
                HarbourFfiStatus::Ok
            }
            Err(_) => HarbourFfiStatus::InvalidArgument,
        }
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_bigint_modpow(
    base: *const u32,
    base_len: usize,
    exp: *const u32,
    exp_len: usize,
    modulus: *const u32,
    modulus_len: usize,
    out: *mut HarbourFfiLimbs,
) -> HarbourFfiStatus {
    let res = catch_unwind(AssertUnwindSafe(|| {
        if out.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        unsafe {
            *out = HarbourFfiLimbs::empty();
        }
        let Some(b) = (unsafe { slice_from_raw(base, base_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(e) = (unsafe { slice_from_raw(exp, exp_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(m) = (unsafe { slice_from_raw(modulus, modulus_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        match bigint::modpow(b, e, m) {
            Ok(v) => {
                unsafe {
                    *out = HarbourFfiLimbs::from_vec(v);
                }
                HarbourFfiStatus::Ok
            }
            Err(_) => HarbourFfiStatus::InvalidArgument,
        }
    }));
    res.unwrap_or(HarbourFfiStatus::InternalFault)
}
