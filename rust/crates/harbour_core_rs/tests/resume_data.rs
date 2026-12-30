use harbour_core_rs::ErrorCode;
use harbour_core_rs::resume_data::{ResumeData, decode_resume_data, encode_resume_data};

#[test]
fn default_resume_encodes_to_the_legacy_canonical_schema() {
    let input = ResumeData {
        info_hash: *b"01234567890123456789",
        ..ResumeData::default()
    };
    let expected = concat!(
        "d8:category0:15:completion_modei0e8:dl_limiti0e10:downloadedi0e",
        "15:file_prioritiesle15:final_save_path0:9:info_hash20:012345678901234567894:name0:",
        "6:pausedi0e11:piece_counti0e6:pieces0:9:queue_posi0e9:save_path0:10:saved_timei0e",
        "20:seed_ratio_ovr_millii-1000e17:seed_time_ovr_mini-1e11:seeding_seci0e",
        "10:sequentiali0e4:tagsle8:trackersle8:ul_limiti0e8:uploadedi0e12:uses_inc_exti0e9:web_seedslee"
    );
    assert_eq!(encode_resume_data(&input), expected.as_bytes());
}

#[test]
fn legacy_resume_decodes_a_short_bitfield_and_aliasing_rename_keys() {
    let input = b"d12:file_renamesd2:013:old1:13:newe9:info_hash20:0123456789012345678911:piece_counti9e6:pieces1:\xA07:unknowni3ee";
    let decoded = decode_resume_data(input).unwrap();
    assert_eq!(decoded.piece_count, 9);
    assert_eq!(decoded.pieces, [0xA0]);
    assert_eq!(decoded.file_path_overrides.get(&1).unwrap(), b"old");
    assert!(decoded.seed_ratio_override.is_none());
    assert!(decoded.seed_time_override_minutes.is_none());
}

#[test]
fn accepts_large_piece_count_when_bitfield_backs_it() {
    let mut pieces = vec![0; 2_097_153];
    pieces[2_097_152] = 0x80;
    let resume = ResumeData {
        piece_count: 16_777_217,
        pieces,
        ..ResumeData::default()
    };
    let decoded = decode_resume_data(&encode_resume_data(&resume)).unwrap();
    assert_eq!(decoded.piece_count, 16_777_217);
    assert_eq!(decoded.pieces, resume.pieces);
}

#[test]
fn rejects_more_than_the_allowed_unbacked_piece_count() {
    let mut input =
        b"d9:info_hash20:0123456789012345678911:piece_counti16777225e6:pieces1:".to_vec();
    input.extend_from_slice(b"\x80e");
    assert_eq!(
        decode_resume_data(&input).unwrap_err().code,
        ErrorCode::OutOfRange
    );

    let count_offset = b"d9:info_hash20:0123456789012345678911:piece_counti".len();
    input[count_offset..count_offset + 8].copy_from_slice(b"16777224");
    assert_eq!(decode_resume_data(&input).unwrap().piece_count, 16_777_224);
}

#[test]
fn count_without_bitfield_does_not_create_pieces() {
    let input = b"d9:info_hash20:0123456789012345678911:piece_counti9223372036854775807ee";
    let decoded = decode_resume_data(input).unwrap();
    assert_eq!(decoded.piece_count, 0);
    assert!(decoded.pieces.is_empty());
}
