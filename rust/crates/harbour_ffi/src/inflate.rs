use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::inflate::{inflate_gzip, inflate_raw, inflate_zlib};
use harbour_core_rs::{Error, Result};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, slice_from_raw, status_from_code, write_error,
    write_panic_error,
};

unsafe fn run_inflate(
    input: *const u8,
    input_len: usize,
    max_output_bytes: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
    f: fn(&[u8], usize) -> Result<Vec<u8>>,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return Err(Error::invalid_argument("out_bytes pointer is null"));
        }
        unsafe {
            *out_bytes = HarbourFfiBytes::empty();
        }
        let Some(slice) = (unsafe { slice_from_raw(input, input_len) }) else {
            return Err(Error::invalid_argument("input pointer is null"));
        };
        let decoded = f(slice, max_output_bytes)?;
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(decoded);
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
pub unsafe extern "C" fn harbour_rs_inflate_raw(
    input: *const u8,
    input_len: usize,
    max_output_bytes: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run_inflate(
            input,
            input_len,
            max_output_bytes,
            out_bytes,
            out_error,
            inflate_raw,
        )
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_inflate_zlib(
    input: *const u8,
    input_len: usize,
    max_output_bytes: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run_inflate(
            input,
            input_len,
            max_output_bytes,
            out_bytes,
            out_error,
            inflate_zlib,
        )
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_inflate_gzip(
    input: *const u8,
    input_len: usize,
    max_output_bytes: usize,
    out_bytes: *mut HarbourFfiBytes,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        run_inflate(
            input,
            input_len,
            max_output_bytes,
            out_bytes,
            out_error,
            inflate_gzip,
        )
    }
}
