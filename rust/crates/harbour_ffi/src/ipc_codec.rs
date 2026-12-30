use harbour_core_rs::ipc_codec::{decode_ipc_args, encode_ipc_args};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiBytesList, HarbourFfiStatus, ffi_boundary,
    ffi_bytes, ffi_read,
};

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ipc_encode_args(
    args: *const HarbourFfiByteView,
    args_len: usize,
    max_bytes: usize,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, std::ptr::null_mut(), || {
            let views = ffi_read(args, args_len)?;
            let max_count = max_bytes.saturating_sub(size_of::<u32>()) / size_of::<u32>();
            let args = views
                .iter()
                .take(max_count)
                .map(|&view| ffi_bytes(view))
                .collect::<harbour_core_rs::Result<Vec<_>>>()?;
            Ok(HarbourFfiBytes::from_vec(encode_ipc_args(&args, max_bytes)))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ipc_decode_args(
    payload: HarbourFfiByteView,
    max_bytes: usize,
    out: *mut HarbourFfiBytesList,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, std::ptr::null_mut(), || {
            let payload = ffi_bytes(payload)?;
            Ok(HarbourFfiBytesList::from_vecs(decode_ipc_args(
                payload, max_bytes,
            )))
        })
    }
}
