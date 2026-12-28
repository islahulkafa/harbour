use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::magnet::{MagnetFileRange, format_magnet_uri, parse_magnet_uri};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiBytesList, HarbourFfiStatus,
    harbour_rs_free_bytes, harbour_rs_free_bytes_list, slice_from_raw, status_from_code,
    write_error, write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourMagnetRange {
    pub first: usize,
    pub last: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourMagnetUri {
    pub info_hash: [u8; 20],
    pub has_v1: bool,
    pub info_hash_v1: [u8; 20],
    pub has_v2: bool,
    pub info_hash_v2: [u8; 32],
    pub display_name: HarbourFfiBytes,
    pub trackers: HarbourFfiBytesList,
    pub peer_hints: HarbourFfiBytesList,
    pub web_seeds: HarbourFfiBytesList,
    pub select_only: *mut HarbourMagnetRange,
    pub select_only_len: usize,
    pub select_only_cap: usize,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_magnet_uri(uri: HarbourMagnetUri) {
    unsafe {
        harbour_rs_free_bytes(uri.display_name);
        harbour_rs_free_bytes_list(uri.trackers);
        harbour_rs_free_bytes_list(uri.peer_hints);
        harbour_rs_free_bytes_list(uri.web_seeds);
        if !uri.select_only.is_null() && uri.select_only_cap > 0 {
            drop(Vec::from_raw_parts(
                uri.select_only,
                uri.select_only_len,
                uri.select_only_cap,
            ));
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_magnet_parse(
    uri: *const u8,
    uri_len: usize,
    out_uri: *mut HarbourMagnetUri,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_uri.is_null() {
            return Err(Error::invalid_argument("out_uri pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(uri, uri_len) }) else {
            return Err(Error::invalid_argument("uri pointer is null"));
        };
        let parsed = parse_magnet_uri(slice)?;
        let ranges: Vec<HarbourMagnetRange> = parsed
            .select_only
            .into_iter()
            .map(|r| HarbourMagnetRange {
                first: r.first,
                last: r.last,
            })
            .collect();
        let mut ranges_md = ManuallyDrop::new(ranges);
        unsafe {
            *out_uri = HarbourMagnetUri {
                info_hash: parsed.info_hash,
                has_v1: parsed.info_hash_v1.is_some(),
                info_hash_v1: parsed.info_hash_v1.unwrap_or([0u8; 20]),
                has_v2: parsed.info_hash_v2.is_some(),
                info_hash_v2: parsed.info_hash_v2.unwrap_or([0u8; 32]),
                display_name: HarbourFfiBytes::from_vec(parsed.display_name),
                trackers: HarbourFfiBytesList::from_vecs(parsed.trackers),
                peer_hints: HarbourFfiBytesList::from_vecs(parsed.peer_hints),
                web_seeds: HarbourFfiBytesList::from_vecs(parsed.web_seeds),
                select_only: ranges_md.as_mut_ptr(),
                select_only_len: ranges_md.len(),
                select_only_cap: ranges_md.capacity(),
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
pub unsafe extern "C" fn harbour_rs_magnet_format(
    v1_hash_20: *const u8,
    v2_hash_32: *const u8,
    display_name: *const u8,
    display_name_len: usize,
    trackers: *const HarbourFfiByteView,
    trackers_len: usize,
    select_only: *const HarbourMagnetRange,
    select_only_len: usize,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let v1 = if v1_hash_20.is_null() {
            None
        } else {
            let mut h = [0u8; 20];
            unsafe {
                std::ptr::copy_nonoverlapping(v1_hash_20, h.as_mut_ptr(), 20);
            }
            Some(h)
        };
        let v2 = if v2_hash_32.is_null() {
            None
        } else {
            let mut h = [0u8; 32];
            unsafe {
                std::ptr::copy_nonoverlapping(v2_hash_32, h.as_mut_ptr(), 32);
            }
            Some(h)
        };
        let Some(dn) = (unsafe { slice_from_raw(display_name, display_name_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(tr_views) = (unsafe { slice_from_raw(trackers, trackers_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let mut tr_slices: Vec<&[u8]> = Vec::with_capacity(tr_views.len());
        for tv in tr_views {
            let Some(s) = (unsafe { slice_from_raw(tv.data, tv.len) }) else {
                return HarbourFfiStatus::InvalidArgument;
            };
            tr_slices.push(s);
        }
        let Some(so_raw) = (unsafe { slice_from_raw(select_only, select_only_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let ranges: Vec<MagnetFileRange> = so_raw
            .iter()
            .map(|r| MagnetFileRange {
                first: r.first,
                last: r.last,
            })
            .collect();
        let formatted = format_magnet_uri(v1.as_ref(), v2.as_ref(), dn, &tr_slices, &ranges);
        unsafe {
            *out_bytes = HarbourFfiBytes::from_string(formatted);
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}
