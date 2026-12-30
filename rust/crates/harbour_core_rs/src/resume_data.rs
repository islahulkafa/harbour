use std::collections::BTreeMap;

use crate::bencode::{BVal, OwnedBVal, decode_tree, encode_tree};
use crate::crypto::sha256::Sha256Hash;
use crate::error::{Error, Result};

const MAX_UNBACKED_RESUME_PIECES: usize = 16_777_216;

#[derive(Debug, Clone, Default)]
pub struct ResumeData {
    pub info_hash: [u8; 20],
    pub info_hash_v2: Option<Sha256Hash>,
    pub piece_layers: BTreeMap<Sha256Hash, Vec<Sha256Hash>>,
    pub name: Vec<u8>,
    pub save_path: Vec<u8>,
    pub piece_count: usize,
    pub pieces: Vec<u8>,
    pub file_priorities: Vec<u8>,
    pub uploaded_bytes: u64,
    pub downloaded_bytes: u64,
    pub paused: bool,
    pub sequential: bool,
    pub trackers: Vec<Vec<u8>>,
    pub added_unix_time: i64,
    pub completed_unix_time: i64,
    pub saved_unix_time: i64,
    pub category: Vec<u8>,
    pub tags: Vec<Vec<u8>>,
    pub queue_position: u32,
    pub seeding_seconds: u64,
    pub download_limit_bps: u64,
    pub upload_limit_bps: u64,
    pub web_seeds: Vec<Vec<u8>>,
    pub seed_ratio_override: Option<f64>,
    pub seed_time_override_minutes: Option<i32>,
    pub completion_mode_override: u8,
    pub completion_pending: bool,
    pub final_save_path: Vec<u8>,
    pub uses_incomplete_ext: bool,
    pub first_last_piece_priority: bool,
    pub super_seeding: bool,
    pub auto_tmm: bool,
    pub file_path_overrides: BTreeMap<usize, Vec<u8>>,
}

fn bytes_list(items: &[Vec<u8>], skip_empty: bool) -> OwnedBVal {
    OwnedBVal::List(
        items
            .iter()
            .filter(|v| !skip_empty || !v.is_empty())
            .cloned()
            .map(OwnedBVal::Bytes)
            .collect(),
    )
}

pub fn encode_resume_data(resume: &ResumeData) -> Vec<u8> {
    use OwnedBVal::{Bytes, Dict, Int, List};

    let mut entries = BTreeMap::new();
    let mut insert = |k: &[u8], v| {
        entries.insert(k.to_vec(), v);
    };
    let seed_ratio_milli = resume
        .seed_ratio_override
        .filter(|v| *v >= 0.0)
        .map_or(-1000, |v| (v * 1000.0) as i64);
    insert(b"info_hash", Bytes(resume.info_hash.to_vec()));
    insert(b"name", Bytes(resume.name.clone()));
    insert(b"save_path", Bytes(resume.save_path.clone()));
    insert(b"piece_count", Int(resume.piece_count as i64));
    insert(b"pieces", Bytes(resume.pieces.clone()));
    insert(
        b"file_priorities",
        List(
            resume
                .file_priorities
                .iter()
                .map(|&p| Int(i64::from(p)))
                .collect(),
        ),
    );
    insert(b"uploaded", Int(resume.uploaded_bytes as i64));
    insert(b"downloaded", Int(resume.downloaded_bytes as i64));
    insert(b"paused", Int(i64::from(resume.paused)));
    insert(b"sequential", Int(i64::from(resume.sequential)));
    insert(b"saved_time", Int(resume.saved_unix_time));
    if resume.added_unix_time > 0 {
        insert(b"added_unix_time", Int(resume.added_unix_time));
    }
    if resume.completed_unix_time > 0 {
        insert(b"completed_unix_time", Int(resume.completed_unix_time));
    }
    insert(b"trackers", bytes_list(&resume.trackers, false));
    insert(b"category", Bytes(resume.category.clone()));
    insert(b"tags", bytes_list(&resume.tags, true));
    insert(b"queue_pos", Int(i64::from(resume.queue_position)));
    insert(b"seeding_sec", Int(resume.seeding_seconds as i64));
    insert(b"dl_limit", Int(resume.download_limit_bps as i64));
    insert(b"ul_limit", Int(resume.upload_limit_bps as i64));
    insert(b"web_seeds", bytes_list(&resume.web_seeds, true));
    insert(b"seed_ratio_ovr_milli", Int(seed_ratio_milli));
    insert(
        b"completion_mode",
        Int(i64::from(resume.completion_mode_override)),
    );
    insert(
        b"seed_time_ovr_min",
        Int(i64::from(resume.seed_time_override_minutes.unwrap_or(-1))),
    );
    insert(b"final_save_path", Bytes(resume.final_save_path.clone()));
    insert(b"uses_inc_ext", Int(i64::from(resume.uses_incomplete_ext)));
    for (key, enabled) in [
        (b"completion_pending".as_slice(), resume.completion_pending),
        (b"first_last_priority", resume.first_last_piece_priority),
        (b"super_seeding", resume.super_seeding),
        (b"auto_tmm", resume.auto_tmm),
    ] {
        if enabled {
            insert(key, Int(1));
        }
    }
    let renames: BTreeMap<_, _> = resume
        .file_path_overrides
        .iter()
        .filter(|(_, path)| !path.is_empty())
        .map(|(idx, path)| (idx.to_string().into_bytes(), Bytes(path.clone())))
        .collect();
    if !renames.is_empty() {
        insert(b"file_renames", Dict(renames));
    }
    if let Some(hash) = resume.info_hash_v2 {
        insert(b"info_hash_v2", Bytes(hash.to_vec()));
    }
    if !resume.piece_layers.is_empty() {
        insert(
            b"piece_layers",
            Dict(
                resume
                    .piece_layers
                    .iter()
                    .map(|(root, hashes)| (root.to_vec(), Bytes(hashes.as_flattened().to_vec())))
                    .collect(),
            ),
        );
    }
    encode_tree(&Dict(entries))
}

pub fn decode_resume_data(data: &[u8]) -> Result<ResumeData> {
    let decoded = decode_tree(data, 64, false, false)?;
    let dict = decoded
        .root
        .as_dict()
        .ok_or_else(|| Error::parse("Resume data must be a Bencode dictionary"))?;
    let int = |key: &[u8]| dict.get(key).and_then(BVal::as_int);
    let bytes = |key: &[u8]| dict.get(key).and_then(BVal::as_bytes);
    let list = |key: &[u8]| dict.get(key).and_then(BVal::as_list).unwrap_or_default();
    let entries = |key: &[u8]| dict.get(key).and_then(BVal::as_dict).into_iter().flatten();
    let strings = |key: &[u8], skip_empty: bool| {
        list(key)
            .iter()
            .filter_map(BVal::as_bytes)
            .filter(|v| !skip_empty || !v.is_empty())
            .map(<[u8]>::to_vec)
            .collect()
    };
    let string = |key: &[u8]| bytes(key).unwrap_or_default().to_vec();
    let clamped = |key: &[u8]| int(key).unwrap_or_default().max(0);
    let flag = |key: &[u8]| int(key).is_some_and(|val| val != 0);

    let info_hash = bytes(b"info_hash")
        .and_then(|v| v.try_into().ok())
        .ok_or_else(|| Error::parse("Resume data missing valid 20-byte info_hash"))?;
    let piece_count = int(b"piece_count").unwrap_or_default();
    if piece_count < 0 {
        return Err(Error::parse("Negative piece_count in resume data"));
    }
    let (piece_count, pieces) = if let Some(packed) = bytes(b"pieces") {
        let piece_count = usize::try_from(piece_count)
            .map_err(|_| Error::out_of_range("Resume piece_count does not fit in memory"))?;
        let available_bits = packed.len().saturating_mul(8);
        // Bound zero-filling, not the size of a bitfield that is already backed by the input.
        if piece_count.saturating_sub(available_bits) > MAX_UNBACKED_RESUME_PIECES {
            return Err(Error::out_of_range(
                "Too many unbacked pieces in resume data",
            ));
        }
        let len = piece_count.div_ceil(8).min(packed.len());
        (piece_count, packed[..len].to_vec())
    } else {
        // Legacy data without a byte-string bitfield has no pieces and needs no zero-fill.
        (0, Vec::new())
    };

    let mut file_path_overrides = BTreeMap::new();
    for (&key, value) in entries(b"file_renames") {
        if !key.is_empty()
            && key.iter().all(u8::is_ascii_digit)
            && let Some(idx) = std::str::from_utf8(key)
                .ok()
                .and_then(|s| s.parse::<usize>().ok())
            && let Some(path) = value.as_bytes().filter(|v| !v.is_empty())
        {
            file_path_overrides
                .entry(idx)
                .or_insert_with(|| path.to_vec());
        }
    }
    let piece_layers = entries(b"piece_layers")
        .filter_map(|(&key, value)| {
            let root: Sha256Hash = key.try_into().ok()?;
            let (hashes, remainder) = value.as_bytes()?.as_chunks::<32>();
            remainder.is_empty().then(|| (root, hashes.to_vec()))
        })
        .collect();

    Ok(ResumeData {
        info_hash,
        piece_count,
        pieces,
        file_path_overrides,
        piece_layers,
        info_hash_v2: bytes(b"info_hash_v2").and_then(|b| b.try_into().ok()),
        name: string(b"name"),
        save_path: string(b"save_path"),
        file_priorities: list(b"file_priorities")
            .iter()
            .filter_map(BVal::as_int)
            .map(|v| v as u8)
            .collect(),
        uploaded_bytes: clamped(b"uploaded") as u64,
        downloaded_bytes: clamped(b"downloaded") as u64,
        paused: flag(b"paused"),
        sequential: flag(b"sequential"),
        trackers: strings(b"trackers", false),
        added_unix_time: clamped(b"added_unix_time"),
        completed_unix_time: clamped(b"completed_unix_time"),
        saved_unix_time: int(b"saved_time").unwrap_or_default(),
        category: string(b"category"),
        tags: strings(b"tags", true),
        queue_position: clamped(b"queue_pos") as u32,
        seeding_seconds: clamped(b"seeding_sec") as u64,
        download_limit_bps: clamped(b"dl_limit") as u64,
        upload_limit_bps: clamped(b"ul_limit") as u64,
        web_seeds: strings(b"web_seeds", true),
        seed_ratio_override: int(b"seed_ratio_ovr_milli")
            .filter(|v| *v >= 0)
            .map(|v| v as f64 / 1000.0),
        seed_time_override_minutes: int(b"seed_time_ovr_min").map(|v| v as i32),
        completion_mode_override: int(b"completion_mode")
            .filter(|v| (0..=2).contains(v))
            .unwrap_or_default() as u8,
        completion_pending: int(b"completion_pending") == Some(1),
        final_save_path: string(b"final_save_path"),
        uses_incomplete_ext: flag(b"uses_inc_ext"),
        first_last_piece_priority: flag(b"first_last_priority"),
        super_seeding: flag(b"super_seeding"),
        auto_tmm: flag(b"auto_tmm"),
    })
}
