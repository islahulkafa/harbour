use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::extension_protocol as core;
use harbour_core_rs::krpc_codec::Endpoint;
use harbour_core_rs::{Error, Result};

use crate::{
    HarbourEndpoint, HarbourEndpointList, HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus,
    HarbourIpAddr, harbour_rs_free_bytes, harbour_rs_free_endpoint_list, slice_from_raw,
    status_from_code, write_error, write_panic_error,
};

#[repr(C)]
pub struct HarbourExtendedHandshake {
    ut_metadata_id: u8,
    ut_pex_id: u8,
    ut_holepunch_id: u8,
    metadata_size: u32,
    listen_port: u16,
    client_version: HarbourFfiBytes,
    your_ip: HarbourIpAddr,
    has_your_ip: bool,
    reqq: u32,
    upload_only: bool,
}

#[repr(C)]
pub struct HarbourMetadataMessage {
    kind: u8,
    piece: u32,
    total_size: u32,
    payload_offset: usize,
}

#[repr(C)]
pub struct HarbourPexMessage {
    added: HarbourEndpointList,
    dropped: HarbourEndpointList,
}

#[repr(C)]
pub struct HarbourHolepunchMessage {
    kind: u8,
    endpoint: HarbourEndpoint,
    error: u32,
}

unsafe fn run<T>(
    out: *mut T,
    error: *mut HarbourFfiBytes,
    op: impl FnOnce() -> Result<T>,
) -> HarbourFfiStatus {
    match catch_unwind(AssertUnwindSafe(|| {
        if out.is_null() {
            return Err(Error::invalid_argument("null extension codec output"));
        }
        let result = op()?;
        unsafe { out.write(result) };
        Ok(())
    })) {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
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

unsafe fn view<'a>(input: HarbourFfiByteView) -> Result<&'a [u8]> {
    unsafe { slice_from_raw(input.data, input.len) }
        .ok_or_else(|| Error::invalid_argument("null extension codec input"))
}

fn to_endpoint(endpoint: &HarbourEndpoint) -> Endpoint {
    Endpoint {
        ip: endpoint.ip.to_core(),
        port: endpoint.port,
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_handshake_encode(
    input: *const HarbourExtendedHandshake,
    client: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, std::ptr::null_mut(), || {
            let h = input
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("null extension handshake"))?;
            let handshake = core::ExtendedHandshake {
                ut_metadata_id: (h.ut_metadata_id != 0).then_some(h.ut_metadata_id),
                ut_pex_id: (h.ut_pex_id != 0).then_some(h.ut_pex_id),
                ut_holepunch_id: (h.ut_holepunch_id != 0).then_some(h.ut_holepunch_id),
                metadata_size: h.metadata_size,
                listen_port: h.listen_port,
                client_version: view(client)?.to_vec(),
                your_ip: h.has_your_ip.then(|| h.your_ip.to_core()),
                reqq: (h.reqq != 0).then_some(h.reqq),
                upload_only: h.upload_only,
            };
            Ok(HarbourFfiBytes::from_vec(core::encode_extended_handshake(
                &handshake,
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_handshake_parse(
    input: HarbourFfiByteView,
    out: *mut HarbourExtendedHandshake,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, error, || {
            let h = core::parse_extended_handshake(view(input)?)?;
            Ok(HarbourExtendedHandshake {
                ut_metadata_id: h.ut_metadata_id.unwrap_or_default(),
                ut_pex_id: h.ut_pex_id.unwrap_or_default(),
                ut_holepunch_id: h.ut_holepunch_id.unwrap_or_default(),
                metadata_size: h.metadata_size,
                listen_port: h.listen_port,
                client_version: HarbourFfiBytes::from_vec(h.client_version),
                your_ip: h
                    .your_ip
                    .map_or_else(HarbourIpAddr::zero, HarbourIpAddr::from_core),
                has_your_ip: h.your_ip.is_some(),
                reqq: h.reqq.unwrap_or_default(),
                upload_only: h.upload_only,
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_extended_handshake(value: HarbourExtendedHandshake) {
    unsafe { harbour_rs_free_bytes(value.client_version) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_metadata_encode(
    kind: u8,
    piece: u32,
    total_size: u32,
    input: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, std::ptr::null_mut(), || {
            Ok(HarbourFfiBytes::from_vec(core::encode_metadata_message(
                core::MetadataMessage {
                    kind,
                    piece,
                    total_size,
                    data: view(input)?,
                },
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_metadata_parse(
    input: HarbourFfiByteView,
    out: *mut HarbourMetadataMessage,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, error, || {
            let data = view(input)?;
            let msg = core::parse_metadata_message(data)?;
            Ok(HarbourMetadataMessage {
                kind: msg.kind,
                piece: msg.piece,
                total_size: msg.total_size,
                payload_offset: data.len() - msg.data.len(),
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_pex_encode(
    added: *const HarbourEndpoint,
    added_len: usize,
    dropped: *const HarbourEndpoint,
    dropped_len: usize,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, std::ptr::null_mut(), || {
            let endpoints = |ptr, len| {
                slice_from_raw(ptr, len)
                    .map(|items| items.iter().map(to_endpoint).collect::<Vec<_>>())
                    .ok_or_else(|| Error::invalid_argument("null PEX endpoint list"))
            };
            Ok(HarbourFfiBytes::from_vec(core::encode_pex_delta(
                &endpoints(added, added_len)?,
                &endpoints(dropped, dropped_len)?,
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_pex_parse(
    input: HarbourFfiByteView,
    out: *mut HarbourPexMessage,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, error, || {
            let msg = core::parse_pex_message(view(input)?)?;
            Ok(HarbourPexMessage {
                added: HarbourEndpointList::from_endpoints(msg.added),
                dropped: HarbourEndpointList::from_endpoints(msg.dropped),
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_pex_message(value: HarbourPexMessage) {
    unsafe {
        harbour_rs_free_endpoint_list(value.added);
        harbour_rs_free_endpoint_list(value.dropped);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_holepunch_encode(
    input: *const HarbourHolepunchMessage,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, std::ptr::null_mut(), || {
            let msg = input
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("null holepunch message"))?;
            Ok(HarbourFfiBytes::from_vec(core::encode_holepunch_message(
                &core::HolepunchMessage {
                    kind: msg.kind,
                    endpoint: to_endpoint(&msg.endpoint),
                    error: msg.error,
                },
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ext_holepunch_parse(
    input: HarbourFfiByteView,
    out: *mut HarbourHolepunchMessage,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run(out, error, || {
            let msg = core::parse_holepunch_message(view(input)?)?;
            Ok(HarbourHolepunchMessage {
                kind: msg.kind,
                endpoint: HarbourEndpoint {
                    ip: HarbourIpAddr::from_core(msg.endpoint.ip),
                    port: msg.endpoint.port,
                },
                error: msg.error,
            })
        })
    }
}
