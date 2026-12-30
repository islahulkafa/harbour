use std::ptr::null_mut;

use harbour_core_rs::{Error, proxy as core};

use crate::{
    HarbourEndpoint, HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, HarbourIpAddr,
    ffi_boundary, ffi_bytes,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourSocks5Packet {
    pub endpoint: HarbourEndpoint,
    pub domain_offset: usize,
    pub domain_len: usize,
    pub consumed: usize,
}

impl Default for HarbourSocks5Packet {
    fn default() -> Self {
        Self {
            endpoint: HarbourEndpoint {
                ip: HarbourIpAddr::zero(),
                port: 0,
            },
            domain_offset: 0,
            domain_len: 0,
            consumed: 0,
        }
    }
}

impl From<&core::Socks5Packet> for HarbourSocks5Packet {
    fn from(value: &core::Socks5Packet) -> Self {
        let mut out = Self {
            consumed: value.consumed,
            ..Self::default()
        };
        out.endpoint.port = value.port;
        match &value.addr {
            core::Socks5Addr::Ip(ip) => out.endpoint.ip = HarbourIpAddr::from_core(*ip),
            core::Socks5Addr::Domain(range) => {
                out.domain_offset = range.start;
                out.domain_len = range.len();
            }
        }
        out
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_greeting_encode(
    user_pass: bool,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            Ok(HarbourFfiBytes::from_vec(core::encode_socks5_greeting(
                user_pass,
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_method_parse(
    data: HarbourFfiByteView,
    method: *mut u8,
    consumed: *mut usize,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(method, error, || {
            if consumed.is_null() {
                return Err(Error::invalid_argument("Null response length output"));
            }
            consumed.write(0);
            let method = core::parse_socks5_method_selection(ffi_bytes(data)?)?;
            if method.is_some() {
                consumed.write(2);
            }
            Ok(method.unwrap_or(0))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_auth_encode(
    user: HarbourFfiByteView,
    pass: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            Ok(HarbourFfiBytes::from_vec(
                core::encode_socks5_user_pass_auth(ffi_bytes(user)?, ffi_bytes(pass)?)?,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_auth_parse(
    data: HarbourFfiByteView,
    consumed: *mut usize,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    if !consumed.is_null() {
        unsafe { consumed.write(0) };
    }
    unsafe {
        ffi_boundary(consumed, error, || {
            Ok(if core::parse_socks5_user_pass_reply(ffi_bytes(data)?)? {
                2
            } else {
                0
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_connect_encode(
    host: HarbourFfiByteView,
    port: u16,
    ip: *const HarbourIpAddr,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            Ok(HarbourFfiBytes::from_vec(
                core::encode_socks5_connect_request(
                    ffi_bytes(host)?,
                    port,
                    ip.as_ref().map(|ip| ip.to_core()),
                )?,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_connect_parse(
    data: HarbourFfiByteView,
    consumed: *mut usize,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    if !consumed.is_null() {
        unsafe { consumed.write(0) };
    }
    unsafe {
        ffi_boundary(consumed, error, || {
            let mut parsed_len = 0;
            let result = core::parse_socks5_connect_reply(ffi_bytes(data)?, &mut parsed_len);
            consumed.write(parsed_len);
            result.map(|_| parsed_len)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_udp_associate_encode(
    host: HarbourFfiByteView,
    port: u16,
    ip: *const HarbourIpAddr,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            Ok(HarbourFfiBytes::from_vec(
                core::encode_socks5_udp_associate_request(
                    ffi_bytes(host)?,
                    port,
                    ip.as_ref().map(|ip| ip.to_core()),
                )?,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_udp_associate_parse(
    data: HarbourFfiByteView,
    out: *mut HarbourSocks5Packet,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    if !out.is_null() {
        unsafe { out.write(HarbourSocks5Packet::default()) };
    }
    unsafe {
        ffi_boundary(out, error, || {
            let Some(packet) = core::parse_socks5_udp_associate_reply(ffi_bytes(data)?)? else {
                return Ok(HarbourSocks5Packet::default());
            };
            let parsed = HarbourSocks5Packet::from(&packet);
            // A complete failure still carries address metadata for the legacy resolver.
            out.write(parsed);
            packet.check_udp_associate_reply()?;
            Ok(parsed)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_udp_datagram_encode(
    target: *const HarbourEndpoint,
    data: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let target = target
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("Null SOCKS5 target"))?;
            Ok(HarbourFfiBytes::from_vec(core::encode_socks5_udp_datagram(
                target.ip.to_core(),
                target.port,
                ffi_bytes(data)?,
            )?))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_socks5_udp_datagram_parse(
    data: HarbourFfiByteView,
    out: *mut HarbourSocks5Packet,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            Ok(HarbourSocks5Packet::from(&core::parse_socks5_udp_datagram(
                ffi_bytes(data)?,
            )?))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_proxy_base64_encode(
    data: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, null_mut(), || {
            Ok(HarbourFfiBytes::from_vec(core::base64_encode(ffi_bytes(
                data,
            )?)))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_connect_encode(
    host: HarbourFfiByteView,
    port: u16,
    user: HarbourFfiByteView,
    pass: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            Ok(HarbourFfiBytes::from_vec(
                core::encode_http_connect_request(
                    ffi_bytes(host)?,
                    port,
                    ffi_bytes(user)?,
                    ffi_bytes(pass)?,
                )?,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_connect_parse(
    data: HarbourFfiByteView,
    consumed: *mut usize,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(consumed, error, || {
            Ok(core::parse_http_connect_response(ffi_bytes(data)?)?.unwrap_or(0))
        })
    }
}
