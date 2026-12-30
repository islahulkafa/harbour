use std::ffi::c_void;

use harbour_core_rs::torrent_meta::{
    TorrentExportInput, TorrentMeta, export_torrent_bytes, parse_info_dictionary,
    parse_info_dictionary_with_path_key, parse_torrent_bytes, parse_torrent_bytes_with_path_key,
};
use harbour_core_rs::{Error, ErrorCode, Result};

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiBytesList, HarbourFfiStatus, HarbourPieceLayer,
    ffi_boundary, ffi_bytes, ffi_read, harbour_rs_free_bytes, harbour_rs_free_bytes_list,
    into_raw_vec, take_raw_vec,
};

#[repr(C)]
pub struct HarbourTorrentFileEntry {
    pub path_parts: HarbourFfiBytesList,
    pub length: u64,
    pub offset: u64,
    pub is_pad: bool,
    pub has_pieces_root: bool,
    pub pieces_root: [u8; 32],
    pub first_piece: u32,
}

#[repr(C)]
pub struct HarbourTorrentMeta {
    pub version: u8,
    pub has_v1: bool,
    pub has_v2: bool,
    pub info_hash_v1: [u8; 20],
    pub info_hash_v2: [u8; 32],
    pub name: HarbourFfiBytes,
    pub piece_length: u32,
    pub total_pieces: u32,
    pub piece_hashes: HarbourFfiBytes,
    pub piece_layers: *mut HarbourPieceLayer,
    pub piece_layers_len: usize,
    pub piece_layers_cap: usize,
    pub total_length: u64,
    pub files: *mut HarbourTorrentFileEntry,
    pub files_len: usize,
    pub files_cap: usize,
    pub tracker_tiers: *mut HarbourFfiBytesList,
    pub tracker_tiers_len: usize,
    pub tracker_tiers_cap: usize,
    pub web_seeds: HarbourFfiBytesList,
    pub is_private: bool,
    pub raw_info: HarbourFfiBytes,
}

#[repr(C)]
pub struct HarbourByteViewList {
    pub items: *const HarbourFfiByteView,
    pub len: usize,
}

#[repr(C)]
pub struct HarbourPieceLayerView {
    pub root: [u8; 32],
    pub hashes: HarbourFfiByteView,
}

#[repr(C)]
pub struct HarbourTorrentExportInput {
    pub raw_info: HarbourFfiByteView,
    pub tracker_tiers: *const HarbourByteViewList,
    pub tracker_tiers_len: usize,
    pub piece_layers: *const HarbourPieceLayerView,
    pub piece_layers_len: usize,
    pub web_seeds: HarbourByteViewList,
}

impl HarbourPieceLayer {
    pub(crate) fn from_core(root: [u8; 32], hashes: Vec<[u8; 32]>) -> Self {
        Self {
            root,
            hashes: HarbourFfiBytes::from_vec(hashes.into_flattened()),
        }
    }
}

pub(crate) unsafe fn read_piece_layer<'a>(view: HarbourFfiByteView) -> Result<&'a [[u8; 32]]> {
    let (hashes, rem) = unsafe { ffi_bytes(view) }?.as_chunks::<32>();
    if rem.is_empty() {
        Ok(hashes)
    } else {
        Err(Error::invalid_argument("Invalid FFI piece layer size"))
    }
}

pub(crate) unsafe fn free_piece_layers(items: *mut HarbourPieceLayer, len: usize, cap: usize) {
    for item in unsafe { take_raw_vec(items, len, cap) } {
        unsafe { harbour_rs_free_bytes(item.hashes) };
    }
}

pub(crate) unsafe fn read_views<'a>(list: &HarbourByteViewList) -> Result<Vec<&'a [u8]>> {
    unsafe { ffi_read(list.items, list.len)? }
        .iter()
        .map(|&v| unsafe { ffi_bytes(v) })
        .collect()
}

fn to_ffi(meta: TorrentMeta<'_>) -> HarbourTorrentMeta {
    let strings = |items: Vec<&[u8]>| {
        HarbourFfiBytesList::from_vecs(items.into_iter().map(<[u8]>::to_vec).collect())
    };
    let bytes = |item: &[u8]| HarbourFfiBytes::from_vec(item.to_vec());
    let (files, files_len, files_cap) = into_raw_vec(
        meta.files
            .into_iter()
            .map(|f| HarbourTorrentFileEntry {
                path_parts: strings(f.path),
                length: f.length,
                offset: f.offset,
                is_pad: f.is_pad,
                has_pieces_root: f.pieces_root.is_some(),
                pieces_root: f.pieces_root.unwrap_or_default(),
                first_piece: f.first_piece,
            })
            .collect(),
    );
    let (tracker_tiers, tracker_tiers_len, tracker_tiers_cap) =
        into_raw_vec(meta.tracker_tiers.into_iter().map(strings).collect());
    let (piece_layers, piece_layers_len, piece_layers_cap) = into_raw_vec(
        meta.piece_layers
            .into_iter()
            .map(|(root, hashes)| HarbourPieceLayer::from_core(root, hashes))
            .collect(),
    );
    HarbourTorrentMeta {
        version: meta.version as u8,
        has_v1: meta.info_hash_v1.is_some(),
        has_v2: meta.info_hash_v2.is_some(),
        info_hash_v1: meta.info_hash_v1.unwrap_or_default(),
        info_hash_v2: meta.info_hash_v2.unwrap_or_default(),
        name: bytes(meta.name),
        piece_length: meta.piece_length,
        total_pieces: meta.total_pieces,
        piece_hashes: bytes(meta.piece_hashes.as_flattened()),
        piece_layers,
        piece_layers_len,
        piece_layers_cap,
        total_length: meta.total_length,
        files,
        files_len,
        files_cap,
        tracker_tiers,
        tracker_tiers_len,
        tracker_tiers_cap,
        web_seeds: strings(meta.web_seeds),
        is_private: meta.is_private,
        raw_info: bytes(meta.raw_info),
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_torrent_meta(meta: HarbourTorrentMeta) {
    unsafe {
        harbour_rs_free_bytes(meta.name);
        harbour_rs_free_bytes(meta.raw_info);
        harbour_rs_free_bytes(meta.piece_hashes);
        harbour_rs_free_bytes_list(meta.web_seeds);
        free_piece_layers(
            meta.piece_layers,
            meta.piece_layers_len,
            meta.piece_layers_cap,
        );
        for file in take_raw_vec(meta.files, meta.files_len, meta.files_cap) {
            harbour_rs_free_bytes_list(file.path_parts);
        }
        for tier in take_raw_vec(
            meta.tracker_tiers,
            meta.tracker_tiers_len,
            meta.tracker_tiers_cap,
        ) {
            harbour_rs_free_bytes_list(tier);
        }
    }
}

pub type HarbourTorrentPathKey = unsafe extern "C" fn(
    *mut c_void,
    HarbourByteViewList,
    *mut HarbourFfiByteView,
) -> HarbourFfiStatus;

unsafe fn native_path_key(
    path_key: HarbourTorrentPathKey,
    context: *mut c_void,
    path: &[&[u8]],
) -> Result<Vec<u8>> {
    let parts: Vec<_> = path
        .iter()
        .map(|part| HarbourFfiByteView {
            data: part.as_ptr(),
            len: part.len(),
        })
        .collect();
    let mut key = HarbourFfiByteView {
        data: std::ptr::null(),
        len: 0,
    };
    let status = unsafe {
        path_key(
            context,
            HarbourByteViewList {
                items: parts.as_ptr(),
                len: parts.len(),
            },
            &mut key,
        )
    };
    match status {
        HarbourFfiStatus::Ok => {
            // The C++ scratch is borrowed only until the next callback or parse return.
            Ok(unsafe { ffi_bytes(key)? }.to_vec())
        }
        HarbourFfiStatus::ParseError => {
            Err(Error::parse("Invalid native path encoding in torrent"))
        }
        _ => Err(Error::new(
            ErrorCode::InternalFault,
            "Torrent path key callback failed",
        )),
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_torrent_parse_bytes(
    input: HarbourFfiByteView,
    path_key: Option<HarbourTorrentPathKey>,
    context: *mut c_void,
    out: *mut HarbourTorrentMeta,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let input = ffi_bytes(input)?;
            match path_key {
                Some(key) => parse_torrent_bytes_with_path_key(input, |path| {
                    native_path_key(key, context, path)
                }),
                None => parse_torrent_bytes(input),
            }
            .map(to_ffi)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_torrent_parse_info(
    input: HarbourFfiByteView,
    path_key: Option<HarbourTorrentPathKey>,
    context: *mut c_void,
    out: *mut HarbourTorrentMeta,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let input = ffi_bytes(input)?;
            match path_key {
                Some(key) => parse_info_dictionary_with_path_key(input, |path| {
                    native_path_key(key, context, path)
                }),
                None => parse_info_dictionary(input),
            }
            .map(to_ffi)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_torrent_export_bytes(
    input: *const HarbourTorrentExportInput,
    created_by: HarbourFfiByteView,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let input = input
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("Null torrent export input"))?;
            let created_by = std::str::from_utf8(ffi_bytes(created_by)?)
                .map_err(|_| Error::invalid_argument("Invalid UTF-8 created by"))?;
            let data = TorrentExportInput {
                raw_info: ffi_bytes(input.raw_info)?,
                tracker_tiers: ffi_read(input.tracker_tiers, input.tracker_tiers_len)?
                    .iter()
                    .map(|tier| read_views(tier))
                    .collect::<Result<_>>()?,
                piece_layers: ffi_read(input.piece_layers, input.piece_layers_len)?
                    .iter()
                    .map(|pl| Ok((pl.root, read_piece_layer(pl.hashes)?)))
                    .collect::<Result<_>>()?,
                web_seeds: read_views(&input.web_seeds)?,
            };
            export_torrent_bytes(&data, created_by).map(HarbourFfiBytes::from_vec)
        })
    }
}
