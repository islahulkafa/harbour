use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::tracker as core;
use harbour_core_rs::{Error, Result};

use crate::{
    HarbourEndpointList, HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, slice_from_raw,
    status_from_code, write_error, write_panic_error,
};

#[repr(C)]
pub struct HarbourTrackerAnnounce {
    info_hash: [u8; 20],
    peer_id: [u8; 20],
    port: u16,
    uploaded: u64,
    downloaded: u64,
    left: u64,
    event: u8,
    numwant: u32,
    ipv6_hint: HarbourFfiByteView,
    ipv4_hint: HarbourFfiByteView,
}

#[repr(C)]
pub struct HarbourTrackerResponse {
    interval_sec: u32,
    min_interval_sec: u32,
    seeders: u32,
    leechers: u32,
    peers: HarbourEndpointList,
}

#[repr(C)]
pub struct HarbourScrapeStats {
    seeders: u32,
    leechers: u32,
    completed: u32,
}

impl From<core::TrackerResponse> for HarbourTrackerResponse {
    fn from(value: core::TrackerResponse) -> Self {
        Self {
            interval_sec: value.interval_sec,
            min_interval_sec: value.min_interval_sec,
            seeders: value.seeders,
            leechers: value.leechers,
            peers: HarbourEndpointList::from_endpoints(value.peers),
        }
    }
}

impl From<core::ScrapeStats> for HarbourScrapeStats {
    fn from(value: core::ScrapeStats) -> Self {
        Self {
            seeders: value.seeders,
            leechers: value.leechers,
            completed: value.completed,
        }
    }
}

unsafe fn view<'a>(input: HarbourFfiByteView) -> Result<&'a [u8]> {
    unsafe { slice_from_raw(input.data, input.len) }
        .ok_or_else(|| Error::invalid_argument("null tracker input"))
}

unsafe fn request<'a>(ffi: &'a HarbourTrackerAnnounce) -> Result<core::AnnounceRequest<'a>> {
    Ok(core::AnnounceRequest {
        info_hash: ffi.info_hash,
        peer_id: ffi.peer_id,
        port: ffi.port,
        uploaded: ffi.uploaded,
        downloaded: ffi.downloaded,
        left: ffi.left,
        event: match ffi.event {
            1 => core::TrackerEvent::Started,
            2 => core::TrackerEvent::Stopped,
            3 => core::TrackerEvent::Completed,
            _ => core::TrackerEvent::None,
        },
        numwant: ffi.numwant,
        ipv6_hint: unsafe { view(ffi.ipv6_hint)? },
        ipv4_hint: unsafe { view(ffi.ipv4_hint)? },
    })
}

unsafe fn run(error: *mut HarbourFfiBytes, op: impl FnOnce() -> Result<()>) -> HarbourFfiStatus {
    match catch_unwind(AssertUnwindSafe(op)) {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
        Ok(Err(e)) => {
            unsafe { write_error(error, &e) };
            status_from_code(e.code)
        }
        Err(_) => {
            unsafe { write_panic_error(error) };
            HarbourFfiStatus::InternalFault
        }
    }
}

unsafe fn output<T>(
    out: *mut T,
    error: *mut HarbourFfiBytes,
    op: impl FnOnce() -> Result<T>,
) -> HarbourFfiStatus {
    unsafe {
        run(error, || {
            if out.is_null() {
                return Err(Error::invalid_argument("null tracker output"));
            }
            out.write(op()?);
            Ok(())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_announce_url(
    base: HarbourFfiByteView,
    req: *const HarbourTrackerAnnounce,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, std::ptr::null_mut(), || {
            let req = req
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("null tracker request"))?;
            Ok(HarbourFfiBytes::from_vec(core::build_http_announce_url(
                view(base)?,
                &request(req)?,
            )))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_scrape_url(
    base: HarbourFfiByteView,
    hash: *const core::InfoHash,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, std::ptr::null_mut(), || {
            let base = view(base)?;
            Ok(
                match if let Some(hash) = hash.as_ref() {
                    core::build_http_scrape_url(base, hash)
                } else {
                    core::derive_http_scrape_url(base)
                } {
                    Some(url) => HarbourFfiBytes::from_vec(url),
                    None => HarbourFfiBytes::empty(),
                },
            )
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_tracker_parse(
    data: HarbourFfiByteView,
    out: *mut HarbourTrackerResponse,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, error, || {
            Ok(core::parse_http_tracker_response(view(data)?)?.into())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_http_scrape_parse(
    data: HarbourFfiByteView,
    hash: *const core::InfoHash,
    out: *mut HarbourScrapeStats,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, error, || {
            let hash = hash
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("null tracker info hash"))?;
            Ok(core::parse_http_scrape_response(view(data)?, hash)?.into())
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_connect_request(
    transaction: u32,
    out: *mut [u8; 16],
) -> HarbourFfiStatus {
    unsafe {
        output(out, std::ptr::null_mut(), || {
            Ok(core::build_udp_connect_request(transaction))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_announce_request(
    id: u64,
    transaction: u32,
    req: *const HarbourTrackerAnnounce,
    out: *mut [u8; 98],
) -> HarbourFfiStatus {
    unsafe {
        output(out, std::ptr::null_mut(), || {
            let req = req
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("null tracker request"))?;
            Ok(core::build_udp_announce_request(
                id,
                transaction,
                &request(req)?,
            ))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_scrape_request(
    id: u64,
    transaction: u32,
    hashes: *const core::InfoHash,
    count: usize,
    out: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, std::ptr::null_mut(), || {
            let hashes = slice_from_raw(hashes, count)
                .ok_or_else(|| Error::invalid_argument("null tracker info hashes"))?;
            Ok(HarbourFfiBytes::from_vec(core::build_udp_scrape_request(
                id,
                transaction,
                hashes,
            )?))
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_connect_parse(
    data: HarbourFfiByteView,
    transaction: u32,
    out: *mut u64,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, error, || {
            core::parse_udp_connect_response(view(data)?, transaction)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_announce_parse(
    data: HarbourFfiByteView,
    transaction: u32,
    ipv6: bool,
    out: *mut HarbourTrackerResponse,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, error, || {
            Ok(core::parse_udp_announce_response(view(data)?, transaction, ipv6)?.into())
        })
    }
}

#[repr(C)]
pub struct HarbourScrapeList {
    items: *mut HarbourScrapeStats,
    len: usize,
    cap: usize,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_scrape_list(list: HarbourScrapeList) {
    if !list.items.is_null() && list.cap != 0 {
        unsafe { drop(Vec::from_raw_parts(list.items, list.len, list.cap)) };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_udp_tracker_scrape_parse(
    data: HarbourFfiByteView,
    transaction: u32,
    count: usize,
    out: *mut HarbourScrapeList,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        output(out, error, || {
            let parsed = core::parse_udp_scrape_response(view(data)?, transaction, count)?;
            let mut stats = std::mem::ManuallyDrop::new(
                parsed
                    .into_iter()
                    .map(HarbourScrapeStats::from)
                    .collect::<Vec<_>>(),
            );
            Ok(HarbourScrapeList {
                items: stats.as_mut_ptr(),
                len: stats.len(),
                cap: stats.capacity(),
            })
        })
    }
}
