use std::collections::BTreeMap;

use harbour_core_rs::ErrorCode;
use harbour_core_rs::torrent_meta::{
    TorrentExportInput, export_torrent_bytes, parse_info_dictionary,
    parse_info_dictionary_with_path_key, parse_torrent_bytes,
};

#[test]
fn parse_preserves_info_span_and_deduplicates_top_level_urls() {
    let raw_info = b"d6:pieces0:4:name1:x6:lengthi0e12:piece lengthi1ee";
    let mut torrent = b"d8:announce8:http://a13:announce-listll8:http://aee4:info".to_vec();
    torrent.extend_from_slice(raw_info);
    torrent.extend_from_slice(b"8:url-listl8:http://b8:http://b7:ftp://cee");
    let parsed = parse_torrent_bytes(&torrent).unwrap();
    assert_eq!(parsed.raw_info, raw_info);
    assert_eq!(parsed.tracker_tiers, [vec![b"http://a".as_slice()]]);
    assert_eq!(parsed.web_seeds, [b"http://b"]);

    let exported = export_torrent_bytes(
        &TorrentExportInput {
            raw_info: parsed.raw_info,
            tracker_tiers: parsed.tracker_tiers,
            piece_layers: BTreeMap::new(),
            web_seeds: parsed.web_seeds,
        },
        "test",
    )
    .unwrap();
    assert_eq!(exported, b"d8:announce8:http://a13:announce-listll8:http://aee10:created by4:test4:infod6:pieces0:4:name1:x6:lengthi0e12:piece lengthi1ee8:url-listl8:http://bee");
}

#[test]
fn rejects_unrepresentable_v2_layout_before_offset_wraps() {
    let raw_info = b"d9:file treed1:xd0:d6:lengthi70368744177664e11:pieces root32:01234567890123456789012345678901eee12:meta versioni2e4:name1:x12:piece lengthi16384ee";
    assert_eq!(
        parse_info_dictionary(raw_info).unwrap_err().code,
        ErrorCode::OutOfRange
    );
}

fn aliasing_key(path: &[&[u8]]) -> harbour_core_rs::Result<Vec<u8>> {
    Ok(path
        .iter()
        .map(|&part| if part == b"b" { b"a" } else { part })
        .collect::<Vec<_>>()
        .join(&b'/'))
}

#[test]
fn hybrid_matches_both_equal_raw_and_distinct_normalized_path_keys() {
    const HYBRID: &[u8] = b"d9:file treed1:bd0:d6:lengthi1e11:pieces root32:01234567890123456789012345678901eee5:filesld6:lengthi1e4:pathl1:aeee12:meta versioni2e4:name1:x12:piece lengthi16384e6:pieces20:01234567890123456789e";
    assert_eq!(
        parse_info_dictionary(HYBRID).unwrap_err().code,
        ErrorCode::ParseError
    );
    let aliased = parse_info_dictionary_with_path_key(HYBRID, aliasing_key).unwrap();
    assert_eq!(aliased.files[0].path, [b"x", b"a"]);
    assert_eq!(
        aliased.files[0].pieces_root,
        Some(*b"01234567890123456789012345678901")
    );

    let mut matching = HYBRID.to_vec();
    matching[b"d9:file treed1:".len()] = b'a';
    let same_path = parse_info_dictionary(&matching).unwrap();
    assert_eq!(same_path.files[0].pieces_root, aliased.files[0].pieces_root);
}

#[test]
fn v1_rejects_distinct_raw_paths_with_the_same_normalized_key() {
    const INFO: &[u8] = b"d5:filesld6:lengthi0e4:pathl1:aeed6:lengthi0e4:pathl1:beee4:name1:x12:piece lengthi1e6:pieces0:e";
    assert_eq!(parse_info_dictionary(INFO).unwrap().files.len(), 2);
    let err = parse_info_dictionary_with_path_key(INFO, aliasing_key).unwrap_err();
    assert_eq!(err.code, ErrorCode::ParseError);
    assert_eq!(err.message, "Duplicate file path in torrent");
}
