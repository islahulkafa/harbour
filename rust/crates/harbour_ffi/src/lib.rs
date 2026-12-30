#![allow(clippy::missing_safety_doc)]

use std::mem::ManuallyDrop;

use harbour_core_rs::peer_codec::IpAddr;
use harbour_core_rs::{Error, ErrorCode};

pub mod bencode;
pub mod crypto;
pub mod extension_protocol;
pub mod http_client;
pub mod inflate;
pub mod ip_filter;
pub mod ipc_codec;
pub mod krpc_codec;
pub mod lan;
pub mod magnet;
pub mod peer_client_id;
pub mod peer_codec;
pub mod proxy;
pub mod resume_data;
pub mod torrent_meta;
pub mod tracker;
pub mod update_checker;
pub mod url;
pub mod utp_codec;
pub mod xml;

#[cfg(test)]
mod wave2_proxy_lan_tests;

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HarbourFfiStatus {
    Ok = 0,
    InvalidArgument = 1,
    ParseError = 2,
    OutOfRange = 3,
    ProtocolError = 4,
    HashMismatch = 5,
    InternalFault = 6,
    NetworkError = 7,
    NotFound = 8,
    PermissionDenied = 9,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourFfiBytes {
    pub data: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl HarbourFfiBytes {
    pub const fn empty() -> Self {
        Self {
            data: std::ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    pub fn from_vec(vec: Vec<u8>) -> Self {
        let mut vec = ManuallyDrop::new(vec);
        Self {
            data: vec.as_mut_ptr(),
            len: vec.len(),
            cap: vec.capacity(),
        }
    }

    pub fn from_string(s: String) -> Self {
        Self::from_vec(s.into_bytes())
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourFfiBytesList {
    pub items: *mut HarbourFfiBytes,
    pub len: usize,
    pub cap: usize,
}

impl HarbourFfiBytesList {
    pub const fn empty() -> Self {
        Self {
            items: std::ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    pub fn from_vecs(vecs: Vec<Vec<u8>>) -> Self {
        let items: Vec<HarbourFfiBytes> = vecs.into_iter().map(HarbourFfiBytes::from_vec).collect();
        let mut items = ManuallyDrop::new(items);
        Self {
            items: items.as_mut_ptr(),
            len: items.len(),
            cap: items.capacity(),
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourFfiByteView {
    pub data: *const u8,
    pub len: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourFfiLimbs {
    pub data: *mut u32,
    pub len: usize,
    pub cap: usize,
}

impl HarbourFfiLimbs {
    pub const fn empty() -> Self {
        Self {
            data: std::ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    pub fn from_vec(vec: Vec<u32>) -> Self {
        let mut vec = ManuallyDrop::new(vec);
        Self {
            data: vec.as_mut_ptr(),
            len: vec.len(),
            cap: vec.capacity(),
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourIpAddr {
    pub is_v6: bool,
    pub bytes: [u8; 16],
}

impl HarbourIpAddr {
    pub const fn zero() -> Self {
        Self {
            is_v6: false,
            bytes: [0u8; 16],
        }
    }

    pub fn from_core(ip: IpAddr) -> Self {
        match ip {
            IpAddr::V4(v4) => {
                let mut bytes = [0u8; 16];
                bytes[..4].copy_from_slice(&v4);
                Self {
                    is_v6: false,
                    bytes,
                }
            }
            IpAddr::V6(v6) => Self {
                is_v6: true,
                bytes: v6,
            },
        }
    }

    pub fn to_core(self) -> IpAddr {
        if self.is_v6 {
            IpAddr::V6(self.bytes)
        } else {
            IpAddr::V4([self.bytes[0], self.bytes[1], self.bytes[2], self.bytes[3]])
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourEndpoint {
    pub ip: HarbourIpAddr,
    pub port: u16,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourEndpointList {
    pub items: *mut HarbourEndpoint,
    pub len: usize,
    pub cap: usize,
}

impl HarbourEndpointList {
    pub fn from_endpoints(peers: Vec<harbour_core_rs::krpc_codec::Endpoint>) -> Self {
        let (items, len, cap) = into_raw_vec(
            peers
                .into_iter()
                .map(|peer| HarbourEndpoint {
                    ip: HarbourIpAddr::from_core(peer.ip),
                    port: peer.port,
                })
                .collect(),
        );
        Self { items, len, cap }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourKeyValue {
    pub key: HarbourFfiBytes,
    pub value: HarbourFfiBytes,
}

pub(crate) fn into_raw_vec<T>(items: Vec<T>) -> (*mut T, usize, usize) {
    let mut items = ManuallyDrop::new(items);
    (items.as_mut_ptr(), items.len(), items.capacity())
}

pub(crate) unsafe fn take_raw_vec<T>(items: *mut T, len: usize, cap: usize) -> Vec<T> {
    if items.is_null() || cap == 0 {
        Vec::new()
    } else {
        unsafe { Vec::from_raw_parts(items, len, cap) }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_endpoint_list(list: HarbourEndpointList) {
    drop(unsafe { take_raw_vec(list.items, list.len, list.cap) });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_key_value(pair: HarbourKeyValue) {
    unsafe {
        harbour_rs_free_bytes(pair.key);
        harbour_rs_free_bytes(pair.value);
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourDhtNodeInfo {
    pub id: [u8; 20],
    pub ep: HarbourEndpoint,
}

pub(crate) fn status_from_code(code: ErrorCode) -> HarbourFfiStatus {
    match code {
        ErrorCode::InvalidArgument => HarbourFfiStatus::InvalidArgument,
        ErrorCode::ParseError => HarbourFfiStatus::ParseError,
        ErrorCode::OutOfRange => HarbourFfiStatus::OutOfRange,
        ErrorCode::ProtocolError => HarbourFfiStatus::ProtocolError,
        ErrorCode::HashMismatch => HarbourFfiStatus::HashMismatch,
        ErrorCode::InternalFault => HarbourFfiStatus::InternalFault,
        ErrorCode::NetworkError => HarbourFfiStatus::NetworkError,
        ErrorCode::NotFound => HarbourFfiStatus::NotFound,
        ErrorCode::PermissionDenied => HarbourFfiStatus::PermissionDenied,
    }
}

pub(crate) unsafe fn write_error(out_error: *mut HarbourFfiBytes, err: &Error) {
    if !out_error.is_null() {
        unsafe {
            *out_error = HarbourFfiBytes::from_vec(err.message.clone().into_bytes());
        }
    }
}

pub(crate) unsafe fn write_panic_error(out_error: *mut HarbourFfiBytes) {
    if !out_error.is_null() {
        unsafe {
            *out_error = HarbourFfiBytes::from_vec(b"Rust panic across FFI boundary".to_vec());
        }
    }
}

pub(crate) unsafe fn slice_from_raw<'a, T>(ptr: *const T, len: usize) -> Option<&'a [T]> {
    if len == 0 {
        return Some(&[]);
    }
    if ptr.is_null() {
        return None;
    }
    Some(unsafe { std::slice::from_raw_parts(ptr, len) })
}

pub(crate) unsafe fn slice_from_raw_mut<'a, T>(ptr: *mut T, len: usize) -> Option<&'a mut [T]> {
    if len == 0 {
        return Some(&mut []);
    }
    if ptr.is_null() {
        return None;
    }
    Some(unsafe { std::slice::from_raw_parts_mut(ptr, len) })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_bytes(buf: HarbourFfiBytes) {
    if !buf.data.is_null() && buf.cap > 0 {
        unsafe {
            drop(Vec::from_raw_parts(buf.data, buf.len, buf.cap));
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_bytes_list(list: HarbourFfiBytesList) {
    if !list.items.is_null() && list.cap > 0 {
        unsafe {
            let items = Vec::from_raw_parts(list.items, list.len, list.cap);
            for b in items {
                harbour_rs_free_bytes(b);
            }
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourPieceLayer {
    pub root: [u8; 32],
    pub hashes: HarbourFfiBytes,
}

pub(crate) unsafe fn ffi_read<'a, T>(
    ptr: *const T,
    len: usize,
) -> harbour_core_rs::Result<&'a [T]> {
    if len.saturating_mul(std::mem::size_of::<T>()) > isize::MAX as usize {
        return Err(Error::invalid_argument("FFI input slice is too large"));
    }
    unsafe { slice_from_raw(ptr, len) }
        .ok_or_else(|| Error::invalid_argument("Null FFI input slice"))
}

pub(crate) unsafe fn ffi_bytes<'a>(view: HarbourFfiByteView) -> harbour_core_rs::Result<&'a [u8]> {
    unsafe { ffi_read(view.data, view.len) }
}

pub(crate) unsafe fn ffi_boundary<T>(
    out: *mut T,
    error: *mut HarbourFfiBytes,
    action: impl FnOnce() -> harbour_core_rs::Result<T>,
) -> HarbourFfiStatus {
    use std::panic::{AssertUnwindSafe, catch_unwind};

    if out.is_null() {
        return HarbourFfiStatus::InvalidArgument;
    }
    match catch_unwind(AssertUnwindSafe(action)) {
        Ok(Ok(val)) => {
            unsafe { out.write(val) };
            HarbourFfiStatus::Ok
        }
        Ok(Err(err)) => {
            unsafe { write_error(error, &err) };
            status_from_code(err.code)
        }
        Err(_) => {
            unsafe { write_panic_error(error) };
            HarbourFfiStatus::InternalFault
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_limbs(limbs: HarbourFfiLimbs) {
    if !limbs.data.is_null() && limbs.cap > 0 {
        unsafe {
            drop(Vec::from_raw_parts(limbs.data, limbs.len, limbs.cap));
        }
    }
}
