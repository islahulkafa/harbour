use std::panic::{AssertUnwindSafe, catch_unwind};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, HarbourKeyValue, ffi_boundary,
    ffi_bytes, harbour_rs_free_bytes, harbour_rs_free_key_value, into_raw_vec, take_raw_vec,
};
use harbour_core_rs::http_client::{parse_http_response, parse_retry_after_seconds};

#[repr(C)]
pub struct HarbourHttpResponse {
    status_code: i32,
    headers: *mut HarbourKeyValue,
    headers_len: usize,
    headers_cap: usize,
    body: HarbourFfiBytes,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_http_response(response: HarbourHttpResponse) {
    for pair in
        unsafe { take_raw_vec(response.headers, response.headers_len, response.headers_cap) }
    {
        unsafe { harbour_rs_free_key_value(pair) };
    }
    unsafe { harbour_rs_free_bytes(response.body) };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_response_parse(
    data: HarbourFfiByteView,
    max_body_bytes: usize,
    out: *mut HarbourHttpResponse,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let response = parse_http_response(ffi_bytes(data)?, max_body_bytes)?;
            let (headers, headers_len, headers_cap) = into_raw_vec(
                response
                    .headers
                    .into_iter()
                    .map(|(key, value)| HarbourKeyValue {
                        key: HarbourFfiBytes::from_vec(key),
                        value: HarbourFfiBytes::from_vec(value),
                    })
                    .collect(),
            );
            Ok(HarbourHttpResponse {
                status_code: response.status_code,
                headers,
                headers_len,
                headers_cap,
                body: HarbourFfiBytes::from_vec(response.body),
            })
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_retry_after_seconds(
    data: HarbourFfiByteView,
    out: *mut u32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        if out.is_null() {
            return false;
        }
        let Some(seconds) = unsafe { ffi_bytes(data) }
            .ok()
            .and_then(parse_retry_after_seconds)
        else {
            return false;
        };
        unsafe { out.write(seconds) };
        true
    }))
    .unwrap_or(false)
}
