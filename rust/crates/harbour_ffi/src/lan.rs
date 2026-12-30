use std::ptr::null_mut;

use harbour_core_rs::{Error, lan as core};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, ffi_boundary, ffi_bytes, ffi_read,
};

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct HarbourNatPmpMapping {
    pub internal_port: u16,
    pub external_port: u16,
    pub lifetime_sec: u32,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_lsd_encode(
    port: u16,
    hashes: *const core::InfoHash,
    hashes_len: usize,
    cookie: HarbourFfiByteView,
    ipv6: bool,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            Ok(HarbourFfiBytes::from_vec(core::build_lsd_announce_packet(
                port,
                ffi_read(hashes, hashes_len)?,
                ffi_bytes(cookie)?,
                ipv6,
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_lsd_parse(
    data: HarbourFfiByteView,
    cookie: HarbourFfiByteView,
    port: *mut u16,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            if port.is_null() {
                return Err(Error::invalid_argument("Null LSD port output"));
            }
            port.write(0);
            let Some((parsed_port, hashes)) =
                core::parse_lsd_announce_packet(ffi_bytes(data)?, ffi_bytes(cookie)?)
            else {
                return Ok(HarbourFfiBytes::empty());
            };
            port.write(parsed_port);
            Ok(HarbourFfiBytes::from_vec(
                hashes.into_iter().flatten().collect(),
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_natpmp_encode(
    internal_port: u16,
    external_port: u16,
    lifetime_sec: u32,
    tcp: bool,
    out: *mut [u8; 12],
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            Ok(core::build_natpmp_map_request(
                internal_port,
                external_port,
                lifetime_sec,
                tcp,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_natpmp_parse(
    data: HarbourFfiByteView,
    out: *mut HarbourNatPmpMapping,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let core::NatPmpMapping {
                internal_port,
                external_port,
                lifetime_sec,
            } = core::parse_natpmp_map_response(ffi_bytes(data)?)?;
            Ok(HarbourNatPmpMapping {
                internal_port,
                external_port,
                lifetime_sec,
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_upnp_ssdp_location(
    data: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            Ok(core::parse_upnp_ssdp_location(ffi_bytes(data)?)
                .map_or_else(HarbourFfiBytes::empty, |url| {
                    HarbourFfiBytes::from_vec(url.as_bytes().to_vec())
                }))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_upnp_control_url(
    xml: HarbourFfiByteView,
    desc_url: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe { control_url(xml, desc_url, out, core::parse_upnp_control_url) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_upnp_wanip_v1_control_url(
    xml: HarbourFfiByteView,
    desc_url: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe { control_url(xml, desc_url, out, core::parse_upnp_wanip_v1_control_url) }
}

unsafe fn control_url(
    xml: HarbourFfiByteView,
    desc_url: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
    parse: fn(&[u8], &str) -> Option<String>,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            let xml = ffi_bytes(xml)?;
            let url = std::str::from_utf8(ffi_bytes(desc_url)?)
                .ok()
                .and_then(|base| parse(xml, base));
            Ok(url.map_or_else(HarbourFfiBytes::empty, HarbourFfiBytes::from_string))
        })
    }
}
