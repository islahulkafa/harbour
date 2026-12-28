use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::url::{parse_url, percent_encode, resolve_url_reference};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, harbour_rs_free_bytes, slice_from_raw, status_from_code,
    write_error, write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourParsedUrl {
    pub scheme: HarbourFfiBytes,
    pub host: HarbourFfiBytes,
    pub port: u16,
    pub path_and_query: HarbourFfiBytes,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_parsed_url(url: HarbourParsedUrl) {
    unsafe {
        harbour_rs_free_bytes(url.scheme);
        harbour_rs_free_bytes(url.host);
        harbour_rs_free_bytes(url.path_and_query);
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_url_parse(
    url: *const u8,
    url_len: usize,
    out_url: *mut HarbourParsedUrl,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_url.is_null() {
            return Err(Error::invalid_argument("out_url pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(url, url_len) }) else {
            return Err(Error::invalid_argument("url pointer is null"));
        };
        let text =
            std::str::from_utf8(slice).map_err(|_| Error::parse("URL is not valid UTF-8"))?;
        let parsed = parse_url(text)?;
        unsafe {
            *out_url = HarbourParsedUrl {
                scheme: HarbourFfiBytes::from_string(parsed.scheme),
                host: HarbourFfiBytes::from_string(parsed.host),
                port: parsed.port,
                path_and_query: HarbourFfiBytes::from_string(parsed.path_and_query),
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
pub unsafe extern "C" fn harbour_rs_url_resolve(
    base: *const u8,
    base_len: usize,
    reference: *const u8,
    reference_len: usize,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(b) = (unsafe { slice_from_raw(base, base_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(r) = (unsafe { slice_from_raw(reference, reference_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let base_s = String::from_utf8_lossy(b);
        let ref_s = String::from_utf8_lossy(r);
        let resolved = resolve_url_reference(&base_s, &ref_s);
        unsafe {
            *out_bytes = HarbourFfiBytes::from_string(resolved);
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_url_percent_encode(
    data: *const u8,
    len: usize,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_string(percent_encode(slice));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}
