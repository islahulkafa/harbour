use harbour_core_rs::resume_data::{ResumeData, decode_resume_data, encode_resume_data};
use harbour_core_rs::{Error, Result};

use crate::torrent_meta::{free_piece_layers, read_piece_layer};
use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiBytesList, HarbourFfiStatus, HarbourPieceLayer,
    ffi_boundary, ffi_bytes, ffi_read, harbour_rs_free_bytes, harbour_rs_free_bytes_list,
    into_raw_vec, take_raw_vec,
};

#[repr(C)]
pub struct HarbourFileRename {
    pub index: usize,
    pub path: HarbourFfiBytes,
}

#[repr(C)]
pub struct HarbourResumeData {
    pub info_hash: [u8; 20],
    pub has_info_hash_v2: bool,
    pub info_hash_v2: [u8; 32],
    pub name: HarbourFfiBytes,
    pub save_path: HarbourFfiBytes,
    pub piece_count: usize,
    pub pieces: HarbourFfiBytes,
    pub file_priorities: HarbourFfiBytes,
    pub uploaded_bytes: u64,
    pub downloaded_bytes: u64,
    pub paused: bool,
    pub sequential: bool,
    pub trackers: HarbourFfiBytesList,
    pub added_unix_time: i64,
    pub completed_unix_time: i64,
    pub saved_unix_time: i64,
    pub category: HarbourFfiBytes,
    pub tags: HarbourFfiBytesList,
    pub queue_position: u32,
    pub seeding_seconds: u64,
    pub download_limit_bps: u64,
    pub upload_limit_bps: u64,
    pub web_seeds: HarbourFfiBytesList,
    pub seed_ratio_override: f64,
    pub seed_time_override_minutes: i32,
    pub completion_mode_override: u8,
    pub completion_pending: bool,
    pub final_save_path: HarbourFfiBytes,
    pub uses_incomplete_ext: bool,
    pub first_last_piece_priority: bool,
    pub super_seeding: bool,
    pub auto_tmm: bool,
    pub file_renames: *mut HarbourFileRename,
    pub file_renames_len: usize,
    pub file_renames_cap: usize,
    pub piece_layers: *mut HarbourPieceLayer,
    pub piece_layers_len: usize,
    pub piece_layers_cap: usize,
}

impl HarbourResumeData {
    fn from_core(resume: ResumeData) -> Self {
        let bytes = HarbourFfiBytes::from_vec;
        let list = HarbourFfiBytesList::from_vecs;
        let (file_renames, file_renames_len, file_renames_cap) = into_raw_vec(
            resume
                .file_path_overrides
                .into_iter()
                .map(|(index, path)| HarbourFileRename {
                    index,
                    path: bytes(path),
                })
                .collect(),
        );
        let (piece_layers, piece_layers_len, piece_layers_cap) = into_raw_vec(
            resume
                .piece_layers
                .into_iter()
                .map(|(root, hashes)| HarbourPieceLayer::from_core(root, hashes))
                .collect(),
        );
        Self {
            info_hash: resume.info_hash,
            has_info_hash_v2: resume.info_hash_v2.is_some(),
            info_hash_v2: resume.info_hash_v2.unwrap_or_default(),
            name: bytes(resume.name),
            save_path: bytes(resume.save_path),
            piece_count: resume.piece_count,
            pieces: bytes(resume.pieces),
            file_priorities: bytes(resume.file_priorities),
            uploaded_bytes: resume.uploaded_bytes,
            downloaded_bytes: resume.downloaded_bytes,
            paused: resume.paused,
            sequential: resume.sequential,
            trackers: list(resume.trackers),
            added_unix_time: resume.added_unix_time,
            completed_unix_time: resume.completed_unix_time,
            saved_unix_time: resume.saved_unix_time,
            category: bytes(resume.category),
            tags: list(resume.tags),
            queue_position: resume.queue_position,
            seeding_seconds: resume.seeding_seconds,
            download_limit_bps: resume.download_limit_bps,
            upload_limit_bps: resume.upload_limit_bps,
            web_seeds: list(resume.web_seeds),
            seed_ratio_override: resume.seed_ratio_override.unwrap_or(-1.0),
            seed_time_override_minutes: resume.seed_time_override_minutes.unwrap_or(-1),
            completion_mode_override: resume.completion_mode_override,
            completion_pending: resume.completion_pending,
            final_save_path: bytes(resume.final_save_path),
            uses_incomplete_ext: resume.uses_incomplete_ext,
            first_last_piece_priority: resume.first_last_piece_priority,
            super_seeding: resume.super_seeding,
            auto_tmm: resume.auto_tmm,
            file_renames,
            file_renames_len,
            file_renames_cap,
            piece_layers,
            piece_layers_len,
            piece_layers_cap,
        }
    }

    unsafe fn to_core(&self) -> Result<ResumeData> {
        let bytes = |buf: HarbourFfiBytes| unsafe { Ok(ffi_read(buf.data, buf.len)?.to_vec()) };
        let list = |list: HarbourFfiBytesList| {
            unsafe { ffi_read(list.items, list.len)? }
                .iter()
                .map(|&v| bytes(v))
                .collect::<Result<_>>()
        };
        let file_path_overrides = unsafe { ffi_read(self.file_renames, self.file_renames_len)? }
            .iter()
            .map(|r| Ok((r.index, bytes(r.path)?)))
            .collect::<Result<_>>()?;
        let piece_layers = unsafe { ffi_read(self.piece_layers, self.piece_layers_len)? }
            .iter()
            .map(|p| {
                let hashes = unsafe {
                    read_piece_layer(HarbourFfiByteView {
                        data: p.hashes.data,
                        len: p.hashes.len,
                    })?
                };
                Ok((p.root, hashes.to_vec()))
            })
            .collect::<Result<_>>()?;
        Ok(ResumeData {
            info_hash: self.info_hash,
            info_hash_v2: self.has_info_hash_v2.then_some(self.info_hash_v2),
            piece_layers,
            name: bytes(self.name)?,
            save_path: bytes(self.save_path)?,
            piece_count: self.piece_count,
            pieces: bytes(self.pieces)?,
            file_priorities: bytes(self.file_priorities)?,
            uploaded_bytes: self.uploaded_bytes,
            downloaded_bytes: self.downloaded_bytes,
            paused: self.paused,
            sequential: self.sequential,
            trackers: list(self.trackers)?,
            added_unix_time: self.added_unix_time,
            completed_unix_time: self.completed_unix_time,
            saved_unix_time: self.saved_unix_time,
            category: bytes(self.category)?,
            tags: list(self.tags)?,
            queue_position: self.queue_position,
            seeding_seconds: self.seeding_seconds,
            download_limit_bps: self.download_limit_bps,
            upload_limit_bps: self.upload_limit_bps,
            web_seeds: list(self.web_seeds)?,
            seed_ratio_override: Some(self.seed_ratio_override),
            seed_time_override_minutes: Some(self.seed_time_override_minutes),
            completion_mode_override: self.completion_mode_override,
            completion_pending: self.completion_pending,
            final_save_path: bytes(self.final_save_path)?,
            uses_incomplete_ext: self.uses_incomplete_ext,
            first_last_piece_priority: self.first_last_piece_priority,
            super_seeding: self.super_seeding,
            auto_tmm: self.auto_tmm,
            file_path_overrides,
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_resume_data(resume: HarbourResumeData) {
    unsafe {
        for bytes in [
            resume.name,
            resume.save_path,
            resume.pieces,
            resume.file_priorities,
            resume.category,
            resume.final_save_path,
        ] {
            harbour_rs_free_bytes(bytes);
        }
        for list in [resume.trackers, resume.tags, resume.web_seeds] {
            harbour_rs_free_bytes_list(list);
        }
        for rename in take_raw_vec(
            resume.file_renames,
            resume.file_renames_len,
            resume.file_renames_cap,
        ) {
            harbour_rs_free_bytes(rename.path);
        }
        free_piece_layers(
            resume.piece_layers,
            resume.piece_layers_len,
            resume.piece_layers_cap,
        );
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_resume_decode(
    input: HarbourFfiByteView,
    out: *mut HarbourResumeData,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            decode_resume_data(ffi_bytes(input)?).map(HarbourResumeData::from_core)
        })
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_resume_encode(
    input: *const HarbourResumeData,
    out: *mut HarbourFfiBytes,
    error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    unsafe {
        ffi_boundary(out, error, || {
            let input = input
                .as_ref()
                .ok_or_else(|| Error::invalid_argument("Null resume export input"))?
                .to_core()?;
            Ok(HarbourFfiBytes::from_vec(encode_resume_data(&input)))
        })
    }
}
