use std::collections::{BTreeMap, BTreeSet};

use crate::bencode::{BVal, BorrowedDict, OwnedBVal, decode_tree, encode_tree};
use crate::crypto::{
    merkle,
    sha1::sha1_digest,
    sha256::{Sha256Hash, sha256_digest},
};
use crate::error::{Error, Result};

type PieceLayers = BTreeMap<Sha256Hash, Vec<Sha256Hash>>;
type Paths<'a> = Vec<&'a [u8]>;

#[repr(u8)]
#[derive(Debug, Clone, Copy)]
pub enum TorrentVersion {
    V1 = 1,
    V2 = 2,
    Hybrid = 3,
}

#[derive(Debug)]
pub struct TorrentFileEntry<'a> {
    pub path: Paths<'a>,
    pub length: u64,
    pub offset: u64,
    pub is_pad: bool,
    pub pieces_root: Option<Sha256Hash>,
    pub first_piece: u32,
}

#[derive(Debug)]
pub struct TorrentMeta<'a> {
    pub version: TorrentVersion,
    pub info_hash_v1: Option<[u8; 20]>,
    pub info_hash_v2: Option<Sha256Hash>,
    pub name: &'a [u8],
    pub piece_length: u32,
    pub total_pieces: u32,
    pub piece_hashes: &'a [[u8; 20]],
    pub piece_layers: PieceLayers,
    pub total_length: u64,
    pub files: Vec<TorrentFileEntry<'a>>,
    pub tracker_tiers: Vec<Vec<&'a [u8]>>,
    pub web_seeds: Vec<&'a [u8]>,
    pub is_private: bool,
    pub raw_info: &'a [u8],
}

pub struct TorrentExportInput<'a> {
    pub raw_info: &'a [u8],
    pub tracker_tiers: Vec<Vec<&'a [u8]>>,
    pub piece_layers: BTreeMap<Sha256Hash, &'a [[u8; 32]]>,
    pub web_seeds: Vec<&'a [u8]>,
}

fn safe_component(part: &[u8]) -> bool {
    !matches!(part, b"" | b"." | b"..")
        && !part
            .iter()
            .any(|&ch| ch < 0x20 || matches!(ch, b'/' | b'\\' | b':'))
}

fn walk_file_tree<'a>(
    node: &BorrowedDict<'a>,
    path: &mut Paths<'a>,
    files: &mut Vec<TorrentFileEntry<'a>>,
) -> Result<()> {
    for (&key, val) in node {
        if key.is_empty() {
            if val.as_dict().is_none() {
                return Err(Error::parse("V2 file tree leaf must be a dictionary"));
            }
            let length = val
                .get(b"length")
                .and_then(BVal::as_int)
                .ok_or_else(|| Error::parse("V2 file entry missing length"))?;
            let length = u64::try_from(length)
                .map_err(|_| Error::out_of_range("Negative file length in v2 file tree"))?;
            let pieces_root = if length == 0 {
                None
            } else {
                Some(
                    val.get(b"pieces root")
                        .and_then(BVal::as_bytes)
                        .and_then(|v| v.try_into().ok())
                        .ok_or_else(|| {
                            Error::parse("Non-empty v2 file missing 32-byte pieces root")
                        })?,
                )
            };
            files.push(TorrentFileEntry {
                path: path.clone(),
                length,
                offset: 0,
                is_pad: false,
                pieces_root,
                first_piece: 0,
            });
        } else {
            if !safe_component(key) {
                return Err(Error::parse("Unsafe path component in v2 file tree"));
            }
            let child = val
                .as_dict()
                .ok_or_else(|| Error::parse("V2 file tree directory node must be a dictionary"))?;
            path.push(key);
            walk_file_tree(child, path, files)?;
            path.pop();
        }
    }
    Ok(())
}

fn parse_v1_files<'a, K: Ord>(
    info: &BVal<'a>,
    name: &'a [u8],
    piece_length: u64,
    path_key: &mut impl FnMut(&[&'a [u8]]) -> Result<K>,
) -> Result<(Vec<TorrentFileEntry<'a>>, u64)> {
    match (info.get(b"length"), info.get(b"files")) {
        (Some(_), Some(_)) => Err(Error::parse("Torrent info has both 'length' and 'files'")),
        (None, None) => Err(Error::parse("Torrent info missing 'length' and 'files'")),
        (Some(len), None) => {
            let length = len
                .as_int()
                .and_then(|n| u64::try_from(n).ok())
                .ok_or_else(|| Error::parse("Invalid single-file 'length'"))?;
            Ok((
                vec![TorrentFileEntry {
                    path: vec![name],
                    length,
                    offset: 0,
                    is_pad: false,
                    pieces_root: None,
                    first_piece: 0,
                }],
                length,
            ))
        }
        (None, Some(files)) => {
            let list = files
                .as_list()
                .filter(|list| !list.is_empty())
                .ok_or_else(|| Error::parse("Invalid multi-file 'files' list"))?;
            let mut seen = BTreeSet::new();
            let mut files = Vec::with_capacity(list.len());
            let mut offset = 0u64;
            for entry in list {
                if entry.as_dict().is_none() {
                    return Err(Error::parse("Torrent file entry is not a dictionary"));
                }
                let len = entry.get(b"length").and_then(BVal::as_int);
                let path = entry.get(b"path").and_then(BVal::as_list);
                let (len, segments) = len
                    .zip(path)
                    .ok_or_else(|| Error::parse("Torrent file entry missing length or path"))?;
                let length = u64::try_from(len)
                    .map_err(|_| Error::out_of_range("Negative file length in torrent"))?;
                let next = offset
                    .checked_add(length)
                    .ok_or_else(|| Error::out_of_range("Torrent total byte size overflow"))?;
                if segments.is_empty() {
                    return Err(Error::parse("Empty file path list in torrent"));
                }
                let mut path = Vec::with_capacity(segments.len() + 1);
                path.push(name);
                for seg in segments {
                    path.push(
                        seg.as_bytes()
                            .filter(|part| safe_component(part))
                            .ok_or_else(|| Error::parse("Unsafe path component in torrent"))?,
                    );
                }
                let is_pad = path[1] == b".pad"
                    || entry
                        .get(b"attr")
                        .and_then(BVal::as_bytes)
                        .is_some_and(|v| v.contains(&b'p'));
                if !seen.insert(path_key(&path)?) {
                    return Err(Error::parse("Duplicate file path in torrent"));
                }
                let first_piece = u32::try_from(offset / piece_length)
                    .map_err(|_| Error::out_of_range("Torrent file piece index overflow"))?;
                files.push(TorrentFileEntry {
                    path,
                    length,
                    offset,
                    is_pad,
                    pieces_root: None,
                    first_piece,
                });
                offset = next;
            }
            Ok((files, offset))
        }
    }
}

fn parse_info<'a, K: Ord>(
    info: &BVal<'a>,
    raw_info: &'a [u8],
    path_key: &mut impl FnMut(&[&'a [u8]]) -> Result<K>,
) -> Result<TorrentMeta<'a>> {
    let name = info
        .get(b"name")
        .and_then(BVal::as_bytes)
        .ok_or_else(|| Error::parse("Torrent info missing 'name'"))?;
    if !safe_component(name) {
        return Err(Error::parse("Unsafe torrent root 'name'"));
    }
    let piece_length = info
        .get(b"piece length")
        .and_then(BVal::as_int)
        .ok_or_else(|| Error::parse("Torrent info missing 'piece length'"))?;
    let piece_length = u32::try_from(piece_length)
        .ok()
        .filter(|&n| n != 0)
        .ok_or_else(|| Error::out_of_range("Invalid torrent 'piece length'"))?;
    let plen = u64::from(piece_length);
    let is_private = info.get(b"private").and_then(BVal::as_int) == Some(1);
    let has_v2 = match info.get(b"meta version") {
        None => false,
        Some(BVal::Int(2)) => true,
        Some(_) => return Err(Error::parse("Unsupported torrent meta version")),
    };
    let pieces = info.get(b"pieces");
    let has_v1 = pieces.is_some();
    if !has_v1 && !has_v2 {
        return Err(Error::parse(
            "Torrent info missing both v1 'pieces' and v2 'meta version'",
        ));
    }
    let tree = if has_v2 {
        if piece_length < merkle::MERKLE_BLOCK_SIZE as u32 || !piece_length.is_power_of_two() {
            return Err(Error::parse(
                "BEP 52 piece length must be a power of 2 >= 16384",
            ));
        }
        Some(
            info.get(b"file tree")
                .and_then(BVal::as_dict)
                .ok_or_else(|| Error::parse("BEP 52 info missing 'file tree'"))?,
        )
    } else {
        None
    };

    let (piece_hashes, mut files, mut total_length, mut total_pieces) = if let Some(pieces) = pieces
    {
        let (hashes, remainder) = pieces
            .as_bytes()
            .ok_or_else(|| Error::parse("Torrent info 'pieces' is not bytes"))?
            .as_chunks::<20>();
        if !remainder.is_empty() {
            return Err(Error::parse(
                "Torrent 'pieces' length is not a multiple of 20",
            ));
        }
        let (files, length) = parse_v1_files(info, name, plen, path_key)?;
        let count = u32::try_from(length.div_ceil(plen))
            .map_err(|_| Error::out_of_range("Torrent total piece count overflow"))?;
        if count as usize != hashes.len() {
            return Err(Error::parse(
                "Torrent 'pieces' count does not match total length",
            ));
        }
        (hashes, files, length, count)
    } else {
        (&[][..], Vec::new(), 0, 0)
    };

    if let Some(tree) = tree {
        let mut v2_files = Vec::new();
        let single = tree.get(name).and_then(BVal::as_dict).filter(|child| {
            tree.len() == 1 && child.len() == 1 && child.contains_key(b"".as_slice())
        });
        walk_file_tree(single.unwrap_or(tree), &mut vec![name], &mut v2_files)?;
        if v2_files.is_empty() {
            return Err(Error::parse("BEP 52 file tree contains no files"));
        }
        if has_v1 {
            let v1_paths: BTreeMap<_, _> = files
                .iter()
                .enumerate()
                .filter(|(_, file)| !file.is_pad)
                .map(|(idx, file)| Ok((path_key(&file.path)?, idx)))
                .collect::<Result<_>>()?;
            if v1_paths.len() != v2_files.len() {
                return Err(Error::parse("Hybrid torrent v1 and v2 file counts differ"));
            }
            for file in v2_files {
                let idx = *v1_paths
                    .get(&path_key(&file.path)?)
                    .ok_or_else(|| Error::parse("Hybrid torrent file missing from v1 list"))?;
                let target = &mut files[idx];
                if target.length != file.length {
                    return Err(Error::parse("Hybrid torrent file length mismatch"));
                }
                if target.length != 0 && !target.offset.is_multiple_of(plen) {
                    return Err(Error::parse(
                        "Hybrid torrent non-empty file is not piece-aligned",
                    ));
                }
                target.pieces_root = file.pieces_root;
            }
        } else {
            for file in &mut v2_files {
                file.offset = u64::from(total_pieces) * plen;
                file.first_piece = total_pieces;
                total_pieces = u32::try_from(u64::from(total_pieces) + file.length.div_ceil(plen))
                    .map_err(|_| Error::out_of_range("Torrent total piece count overflow"))?;
            }
            total_length = u64::from(total_pieces) * plen;
            files = v2_files;
        }
    }

    let version = if !has_v2 {
        TorrentVersion::V1
    } else if has_v1 {
        TorrentVersion::Hybrid
    } else {
        TorrentVersion::V2
    };
    Ok(TorrentMeta {
        version,
        name,
        piece_length,
        total_pieces,
        piece_hashes,
        total_length,
        files,
        is_private,
        raw_info,
        info_hash_v1: has_v1.then(|| sha1_digest(raw_info)),
        info_hash_v2: has_v2.then(|| sha256_digest(raw_info)),
        piece_layers: BTreeMap::new(),
        tracker_tiers: Vec::new(),
        web_seeds: Vec::new(),
    })
}

pub fn parse_info_dictionary(raw_info: &[u8]) -> Result<TorrentMeta<'_>> {
    parse_info_dictionary_with_path_key(raw_info, |path| Ok(path.to_vec()))
}

/// Parse an info dictionary using caller-provided keys for native path comparisons.
pub fn parse_info_dictionary_with_path_key<'a, K: Ord>(
    raw_info: &'a [u8],
    mut path_key: impl FnMut(&[&'a [u8]]) -> Result<K>,
) -> Result<TorrentMeta<'a>> {
    let decoded = decode_tree(raw_info, 64, false, false)?;
    if decoded.root.as_dict().is_none() {
        return Err(Error::parse("Info slice is not a Bencode dictionary"));
    }
    parse_info(&decoded.root, raw_info, &mut path_key)
}

pub fn parse_torrent_bytes(data: &[u8]) -> Result<TorrentMeta<'_>> {
    parse_torrent_bytes_with_path_key(data, |path| Ok(path.to_vec()))
}

/// Parse a torrent using caller-provided keys for native path comparisons.
pub fn parse_torrent_bytes_with_path_key<'a, K: Ord>(
    data: &'a [u8],
    mut path_key: impl FnMut(&[&'a [u8]]) -> Result<K>,
) -> Result<TorrentMeta<'a>> {
    let decoded = decode_tree(data, 64, false, true)?;
    let info = decoded
        .root
        .get(b"info")
        .ok_or_else(|| Error::parse("Torrent missing 'info' dictionary"))?;
    let raw_info = decoded
        .raw_info
        .ok_or_else(|| Error::parse("Torrent missing 'info' dictionary"))?;
    let mut meta = parse_info(info, raw_info, &mut path_key)?;
    let top = &decoded.root;
    if let Some(tiers) = top.get(b"announce-list").and_then(BVal::as_list) {
        for tier in tiers.iter().filter_map(BVal::as_list) {
            let urls: Vec<_> = tier
                .iter()
                .filter_map(BVal::as_bytes)
                .filter(|url| !url.is_empty())
                .collect();
            if !urls.is_empty() {
                meta.tracker_tiers.push(urls);
            }
        }
    }
    if let Some(ann) = top
        .get(b"announce")
        .and_then(BVal::as_bytes)
        .filter(|url| !url.is_empty())
        && !meta.tracker_tiers.iter().any(|tier| tier.contains(&ann))
    {
        meta.tracker_tiers.insert(0, vec![ann]);
    }
    if let Some(url_list) = top.get(b"url-list") {
        let mut add_seed = |url: &'a [u8]| {
            if (url.starts_with(b"http://") || url.starts_with(b"https://"))
                && !meta.web_seeds.contains(&url)
            {
                meta.web_seeds.push(url);
            }
        };
        if let Some(url) = url_list.as_bytes() {
            add_seed(url);
        }
        if let Some(list) = url_list.as_list() {
            for url in list.iter().filter_map(BVal::as_bytes) {
                add_seed(url);
            }
        }
    }
    if let Some(layers) = top.get(b"piece layers") {
        let layers = layers
            .as_dict()
            .ok_or_else(|| Error::parse("Torrent 'piece layers' must be a dictionary"))?;
        let mut expected = BTreeMap::new();
        let plen = u64::from(meta.piece_length);
        for file in &meta.files {
            if !file.is_pad
                && file.length > plen
                && let Some(root) = file.pieces_root
            {
                expected.entry(root).or_insert(file.length.div_ceil(plen));
            }
        }
        for (&key, val) in layers {
            let root: Sha256Hash = key
                .try_into()
                .map_err(|_| Error::parse("Invalid piece layer entry"))?;
            let raw = val
                .as_bytes()
                .ok_or_else(|| Error::parse("Invalid piece layer entry"))?;
            let Some(&count) = expected.get(&root) else {
                continue;
            };
            if raw.len() as u64 != count * 32 {
                return Err(Error::parse("Piece layer byte length mismatch"));
            }
            // The Merkle helper rounds its input count to a power of two in u32.
            if count > 1 << 31 {
                return Err(Error::out_of_range("Torrent piece layer too large"));
            }
            let hashes = raw.as_chunks::<32>().0;
            if merkle::compute_file_root_from_piece_layer(hashes, meta.piece_length) != root {
                return Err(Error::parse("Piece layer Merkle root mismatch"));
            }
            meta.piece_layers.insert(root, hashes.to_vec());
        }
    }
    Ok(meta)
}

pub fn export_torrent_bytes(meta: &TorrentExportInput<'_>, created_by: &str) -> Result<Vec<u8>> {
    if meta.raw_info.is_empty() {
        return Err(Error::invalid_argument(
            "Cannot export .torrent before metadata has been resolved",
        ));
    }
    use OwnedBVal::{Bytes, Dict, List};
    let urls = |items: &[&[u8]]| {
        items
            .iter()
            .filter(|url| !url.is_empty())
            .map(|url| Bytes(url.to_vec()))
            .collect::<Vec<_>>()
    };
    let tiers: Vec<_> = meta
        .tracker_tiers
        .iter()
        .map(|tier| urls(tier))
        .filter(|tier| !tier.is_empty())
        .map(List)
        .collect();
    let mut out = vec![b'd'];
    let append = |out: &mut Vec<u8>, key: &[u8], val: OwnedBVal| {
        out.extend(encode_tree(&Bytes(key.to_vec())));
        out.extend(encode_tree(&val));
    };
    if let Some(announce) = meta
        .tracker_tiers
        .iter()
        .flatten()
        .find(|url| !url.is_empty())
    {
        append(&mut out, b"announce", Bytes(announce.to_vec()));
        append(&mut out, b"announce-list", List(tiers));
    }
    append(
        &mut out,
        b"created by",
        Bytes(created_by.as_bytes().to_vec()),
    );
    out.extend_from_slice(b"4:info");
    out.extend_from_slice(meta.raw_info);
    if !meta.piece_layers.is_empty() {
        append(
            &mut out,
            b"piece layers",
            Dict(
                meta.piece_layers
                    .iter()
                    .map(|(root, hashes)| (root.to_vec(), Bytes(hashes.as_flattened().to_vec())))
                    .collect(),
            ),
        );
    }
    let seeds = urls(&meta.web_seeds);
    if !seeds.is_empty() {
        append(&mut out, b"url-list", List(seeds));
    }
    out.push(b'e');
    Ok(out)
}
