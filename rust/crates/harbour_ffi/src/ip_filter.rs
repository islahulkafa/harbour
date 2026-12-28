use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::ip_filter::{IpFilterData, IpRangeV4, IpRangeV6, finalize, parse};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, slice_from_raw, status_from_code, write_error,
    write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourIpRangeV4 {
    pub start: u32,
    pub end: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourIpRangeV6 {
    pub start: [u8; 16],
    pub end: [u8; 16],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourIpFilterData {
    pub v4: *mut HarbourIpRangeV4,
    pub v4_len: usize,
    pub v4_cap: usize,
    pub v6: *mut HarbourIpRangeV6,
    pub v6_len: usize,
    pub v6_cap: usize,
}

fn pack(data: IpFilterData) -> HarbourIpFilterData {
    let v4: Vec<HarbourIpRangeV4> = data
        .v4
        .into_iter()
        .map(|r| HarbourIpRangeV4 {
            start: r.start,
            end: r.end,
        })
        .collect();
    let v6: Vec<HarbourIpRangeV6> = data
        .v6
        .into_iter()
        .map(|r| HarbourIpRangeV6 {
            start: r.start,
            end: r.end,
        })
        .collect();
    let mut v4_md = ManuallyDrop::new(v4);
    let mut v6_md = ManuallyDrop::new(v6);
    HarbourIpFilterData {
        v4: v4_md.as_mut_ptr(),
        v4_len: v4_md.len(),
        v4_cap: v4_md.capacity(),
        v6: v6_md.as_mut_ptr(),
        v6_len: v6_md.len(),
        v6_cap: v6_md.capacity(),
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_ip_filter(data: HarbourIpFilterData) {
    unsafe {
        if !data.v4.is_null() && data.v4_cap > 0 {
            drop(Vec::from_raw_parts(data.v4, data.v4_len, data.v4_cap));
        }
        if !data.v6.is_null() && data.v6_cap > 0 {
            drop(Vec::from_raw_parts(data.v6, data.v6_len, data.v6_cap));
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_ip_filter_parse(
    content: *const u8,
    content_len: usize,
    out_data: *mut HarbourIpFilterData,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_data.is_null() {
            return Err(Error::invalid_argument("out_data pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(content, content_len) }) else {
            return Err(Error::invalid_argument("content pointer is null"));
        };
        unsafe {
            *out_data = pack(parse(slice));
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
pub unsafe extern "C" fn harbour_rs_ip_filter_finalize(
    v4: *const HarbourIpRangeV4,
    v4_len: usize,
    v6: *const HarbourIpRangeV6,
    v6_len: usize,
    out_data: *mut HarbourIpFilterData,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_data.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(r4) = (unsafe { slice_from_raw(v4, v4_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(r6) = (unsafe { slice_from_raw(v6, v6_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let data = IpFilterData {
            v4: r4
                .iter()
                .map(|r| IpRangeV4 {
                    start: r.start,
                    end: r.end,
                })
                .collect(),
            v6: r6
                .iter()
                .map(|r| IpRangeV6 {
                    start: r.start,
                    end: r.end,
                })
                .collect(),
        };
        unsafe {
            *out_data = pack(finalize(data));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}
