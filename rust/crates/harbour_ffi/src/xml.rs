use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::xml::rss::parse_rss_feed_xml;
use harbour_core_rs::xml::torznab::{parse_torznab_caps, parse_torznab_feed};

use crate::{
    HarbourFfiBytes, HarbourFfiStatus, harbour_rs_free_bytes, slice_from_raw, status_from_code,
    write_error, write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourRssArticle {
    pub guid: HarbourFfiBytes,
    pub title: HarbourFfiBytes,
    pub torrent_url: HarbourFfiBytes,
    pub published: HarbourFfiBytes,
    pub size_bytes: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourRssParsedFeed {
    pub title: HarbourFfiBytes,
    pub articles: *mut HarbourRssArticle,
    pub articles_len: usize,
    pub articles_cap: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourTorznabCategory {
    pub id: u32,
    pub name: HarbourFfiBytes,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourTorznabCaps {
    pub categories: *mut HarbourTorznabCategory,
    pub len: usize,
    pub cap: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourTorznabResult {
    pub title: HarbourFfiBytes,
    pub indexer_name: HarbourFfiBytes,
    pub indexer_id: HarbourFfiBytes,
    pub download_url: HarbourFfiBytes,
    pub magnet_url: HarbourFfiBytes,
    pub info_hash: HarbourFfiBytes,
    pub category: HarbourFfiBytes,
    pub published: HarbourFfiBytes,
    pub size_bytes: u64,
    pub seeders: u32,
    pub peers: u32,
    pub download_volume_factor: f64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourTorznabFeed {
    pub rows: *mut HarbourTorznabResult,
    pub len: usize,
    pub cap: usize,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_rss_feed(feed: HarbourRssParsedFeed) {
    unsafe {
        harbour_rs_free_bytes(feed.title);
        if !feed.articles.is_null() && feed.articles_cap > 0 {
            let items = Vec::from_raw_parts(feed.articles, feed.articles_len, feed.articles_cap);
            for a in items {
                harbour_rs_free_bytes(a.guid);
                harbour_rs_free_bytes(a.title);
                harbour_rs_free_bytes(a.torrent_url);
                harbour_rs_free_bytes(a.published);
            }
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_torznab_feed(feed: HarbourTorznabFeed) {
    unsafe {
        if !feed.rows.is_null() && feed.cap > 0 {
            let items = Vec::from_raw_parts(feed.rows, feed.len, feed.cap);
            for r in items {
                harbour_rs_free_bytes(r.title);
                harbour_rs_free_bytes(r.indexer_name);
                harbour_rs_free_bytes(r.indexer_id);
                harbour_rs_free_bytes(r.download_url);
                harbour_rs_free_bytes(r.magnet_url);
                harbour_rs_free_bytes(r.info_hash);
                harbour_rs_free_bytes(r.category);
                harbour_rs_free_bytes(r.published);
            }
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_torznab_caps(caps: HarbourTorznabCaps) {
    unsafe {
        if !caps.categories.is_null() && caps.cap > 0 {
            let items = Vec::from_raw_parts(caps.categories, caps.len, caps.cap);
            for c in items {
                harbour_rs_free_bytes(c.name);
            }
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_rss_parse_xml(
    xml: *const u8,
    xml_len: usize,
    out_feed: *mut HarbourRssParsedFeed,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_feed.is_null() {
            return Err(Error::invalid_argument("out_feed pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(xml, xml_len) }) else {
            return Err(Error::invalid_argument("xml pointer is null"));
        };
        let parsed = parse_rss_feed_xml(slice)?;
        let articles: Vec<HarbourRssArticle> = parsed
            .articles
            .into_iter()
            .map(|a| HarbourRssArticle {
                guid: HarbourFfiBytes::from_string(a.guid),
                title: HarbourFfiBytes::from_string(a.title),
                torrent_url: HarbourFfiBytes::from_string(a.torrent_url),
                published: HarbourFfiBytes::from_string(a.published),
                size_bytes: a.size_bytes,
            })
            .collect();
        let mut md = ManuallyDrop::new(articles);
        unsafe {
            *out_feed = HarbourRssParsedFeed {
                title: HarbourFfiBytes::from_string(parsed.title),
                articles: md.as_mut_ptr(),
                articles_len: md.len(),
                articles_cap: md.capacity(),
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
pub unsafe extern "C" fn harbour_rs_torznab_parse_feed(
    xml: *const u8,
    xml_len: usize,
    indexer_id: *const u8,
    indexer_id_len: usize,
    indexer_name: *const u8,
    indexer_name_len: usize,
    out_feed: *mut HarbourTorznabFeed,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_feed.is_null() {
            return Err(Error::invalid_argument("out_feed pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(xml, xml_len) }) else {
            return Err(Error::invalid_argument("xml pointer is null"));
        };
        let Some(id_slice) = (unsafe { slice_from_raw(indexer_id, indexer_id_len) }) else {
            return Err(Error::invalid_argument("indexer_id pointer is null"));
        };
        let Some(name_slice) = (unsafe { slice_from_raw(indexer_name, indexer_name_len) }) else {
            return Err(Error::invalid_argument("indexer_name pointer is null"));
        };
        let id_str = String::from_utf8_lossy(id_slice);
        let name_str = String::from_utf8_lossy(name_slice);
        let rows = parse_torznab_feed(slice, &id_str, &name_str)?;
        let out_rows: Vec<HarbourTorznabResult> = rows
            .into_iter()
            .map(|r| HarbourTorznabResult {
                title: HarbourFfiBytes::from_string(r.title),
                indexer_name: HarbourFfiBytes::from_string(r.indexer_name),
                indexer_id: HarbourFfiBytes::from_string(r.indexer_id),
                download_url: HarbourFfiBytes::from_string(r.download_url),
                magnet_url: HarbourFfiBytes::from_string(r.magnet_url),
                info_hash: HarbourFfiBytes::from_string(r.info_hash),
                category: HarbourFfiBytes::from_string(r.category),
                published: HarbourFfiBytes::from_string(r.published),
                size_bytes: r.size_bytes,
                seeders: r.seeders,
                peers: r.peers,
                download_volume_factor: r.download_volume_factor,
            })
            .collect();
        let mut md = ManuallyDrop::new(out_rows);
        unsafe {
            *out_feed = HarbourTorznabFeed {
                rows: md.as_mut_ptr(),
                len: md.len(),
                cap: md.capacity(),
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
pub unsafe extern "C" fn harbour_rs_torznab_parse_caps(
    xml: *const u8,
    xml_len: usize,
    out_caps: *mut HarbourTorznabCaps,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_caps.is_null() {
            return Err(Error::invalid_argument("out_caps pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(xml, xml_len) }) else {
            return Err(Error::invalid_argument("xml pointer is null"));
        };
        let cats = parse_torznab_caps(slice)?;
        let out_cats: Vec<HarbourTorznabCategory> = cats
            .into_iter()
            .map(|c| HarbourTorznabCategory {
                id: c.id,
                name: HarbourFfiBytes::from_string(c.name),
            })
            .collect();
        let mut md = ManuallyDrop::new(out_cats);
        unsafe {
            *out_caps = HarbourTorznabCaps {
                categories: md.as_mut_ptr(),
                len: md.len(),
                cap: md.capacity(),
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
