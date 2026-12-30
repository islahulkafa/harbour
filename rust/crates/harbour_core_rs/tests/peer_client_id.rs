use harbour_core_rs::peer_client_id::decode_peer_client_name;

fn peer_id(prefix: &[u8]) -> [u8; 20] {
    let mut id = [0; 20];
    id[..prefix.len()].copy_from_slice(prefix);
    id
}

#[test]
fn extension_version_is_sanitized_without_utf8_conversion() {
    let id = peer_id(b"-qB4500-");
    assert_eq!(
        decode_peer_client_name(&id, b" \tClient\x00\x0b\x0c\n  v\r\x7f1 \xff "),
        b"Client v1 \xff"
    );
    assert_eq!(
        decode_peer_client_name(&id, b" \0\t\x7f "),
        b"qBittorrent 4.5.0"
    );
}

#[test]
fn extension_version_cap_counts_bytes_and_removes_trailing_space() {
    let id = [0; 20];
    let mut version = vec![b'a'; 63];
    version.extend_from_slice(b"\xc3\xa9");
    let mut expected = vec![b'a'; 63];
    expected.push(0xc3);
    assert_eq!(decode_peer_client_name(&id, &version), expected);

    version.truncate(63);
    version.extend_from_slice(b" b");
    assert_eq!(decode_peer_client_name(&id, &version), vec![b'a'; 63]);
}

#[test]
fn azureus_decodes_base62_until_first_invalid_digit() {
    for (prefix, expected) in [
        (b"-LT9AZz-", "libtorrent 9.10.35.61"),
        (b"-TRa0?2-", "Transmission 36.0"),
        (b"-DE?123-", "Deluge"),
        (b"-lt0010-", "rTorrent 0.0.1"),
    ] {
        assert_eq!(
            decode_peer_client_name(&peer_id(prefix), b""),
            expected.as_bytes()
        );
    }
}

#[test]
fn unknown_azureus_client_uses_sanitized_raw_prefix() {
    assert_eq!(
        decode_peer_client_name(&peer_id(b"-Z\xff0  \x7f-"), b""),
        b"Z\xff0"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"-\0\0\0\0\0\0-"), b""),
        b"Unknown"
    );
}

#[test]
fn mainline_requires_single_digits_and_exact_separators() {
    assert_eq!(
        decode_peer_client_name(&peer_id(b"M1-2-3--"), b""),
        b"Mainline 1.2.3"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"M1-2-a--"), b""),
        b"Unknown"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"M1-2-3-x"), b""),
        b"Unknown"
    );
}

#[test]
fn shadow_requires_three_base62_digits_and_exact_separators() {
    assert_eq!(
        decode_peer_client_name(&peer_id(b"TZA0---x"), b""),
        b"BitTornado 35.10.0"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"OAz9---"), b""),
        b"Osprey Permaseed 10.61.9"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"S?01---"), b""),
        b"Unknown"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"S901--x"), b""),
        b"Unknown"
    );
    assert_eq!(
        decode_peer_client_name(&peer_id(b"X901---"), b""),
        b"Unknown"
    );
}
