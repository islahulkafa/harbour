use harbour_core_rs::{Error, peer_client_id::decode_peer_client_name};

use crate::{HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, ffi_boundary, ffi_bytes};

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_peer_decode_client_name(
    peer_id: *const u8,
    ext_client_version: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, std::ptr::null_mut(), || {
            let peer_id = peer_id
                .cast::<[u8; 20]>()
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("Null peer ID"))?;
            let ext_client_version = ffi_bytes(ext_client_version)?;
            Ok(HarbourFfiBytes::from_vec(decode_peer_client_name(
                peer_id,
                ext_client_version,
            )))
        })
    }
}
