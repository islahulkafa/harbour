#![allow(clippy::missing_safety_doc)]

use std::mem::ManuallyDrop;

use harbour_core_rs::peer_codec::IpAddr;
use harbour_core_rs::{Error, ErrorCode};

pub mod bencode;
pub mod crypto;
pub mod inflate;
pub mod ip_filter;
pub mod krpc_codec;
pub mod magnet;
pub mod peer_codec;
pub mod url;
pub mod utp_codec;
pub mod xml;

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

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_limbs(limbs: HarbourFfiLimbs) {
    if !limbs.data.is_null() && limbs.cap > 0 {
        unsafe {
            drop(Vec::from_raw_parts(limbs.data, limbs.len, limbs.cap));
        }
    }
}
