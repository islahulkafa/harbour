use harbour_core_rs::ipc_codec::{MAX_IPC_PAYLOAD_BYTES, decode_ipc_args, encode_ipc_args};

#[test]
fn empty_argument_list_has_a_zero_count() {
    assert_eq!(encode_ipc_args(&[], MAX_IPC_PAYLOAD_BYTES), [0; 4]);
    assert!(decode_ipc_args(&[0; 4], MAX_IPC_PAYLOAD_BYTES).is_empty());
    assert!(encode_ipc_args(&[], 3).is_empty());
}

#[test]
fn binary_and_unicode_arguments_round_trip_with_little_endian_lengths() {
    let args: &[&[u8]] = &[b"\0\xff", b"", "é".as_bytes()];
    let expected = [
        3, 0, 0, 0, 2, 0, 0, 0, 0, 255, 0, 0, 0, 0, 2, 0, 0, 0, 195, 169,
    ];
    assert_eq!(encode_ipc_args(args, MAX_IPC_PAYLOAD_BYTES), expected);
    assert_eq!(decode_ipc_args(&expected, MAX_IPC_PAYLOAD_BYTES), args);
}

#[test]
fn encodes_only_the_prefix_that_fits_and_writes_its_actual_count() {
    let first = vec![0xff; 65_527];
    let args: &[&[u8]] = &[&first, b"too long", b""];
    let payload = encode_ipc_args(args, MAX_IPC_PAYLOAD_BYTES);
    assert_eq!(payload.len(), 65_535);
    assert_eq!(&payload[..8], &[1, 0, 0, 0, 247, 255, 0, 0]);
    assert_eq!(decode_ipc_args(&payload, MAX_IPC_PAYLOAD_BYTES), [first]);

    let args: &[&[u8]] = &[b"a", b"", b""];
    let payload = encode_ipc_args(args, 13);
    assert_eq!(payload, [2, 0, 0, 0, 1, 0, 0, 0, b'a', 0, 0, 0, 0]);
}

#[test]
fn rejects_truncated_count_length_or_argument() {
    for payload in [
        &[1, 0, 0][..],
        &[1, 0, 0, 0, 0, 0, 0],
        &[2, 0, 0, 0, 1, 0, 0, 0, b'x', 2, 0, 0, 0, b'y'],
    ] {
        assert!(decode_ipc_args(payload, MAX_IPC_PAYLOAD_BYTES).is_empty());
    }
}

#[test]
fn rejects_oversized_payload_count_and_length() {
    let valid = [1, 0, 0, 0, 1, 0, 0, 0, b'x'];
    assert!(decode_ipc_args(&valid, 8).is_empty());
    for payload in [
        &[255, 255, 255, 255, 0, 0, 0, 0],
        &[1, 0, 0, 0, 255, 255, 255, 255],
    ] {
        assert!(decode_ipc_args(payload, MAX_IPC_PAYLOAD_BYTES).is_empty());
    }
}

#[test]
fn rejects_trailing_bytes_after_a_complete_argument() {
    let payload = [1, 0, 0, 0, 1, 0, 0, 0, b'x', 0];
    assert!(decode_ipc_args(&payload, MAX_IPC_PAYLOAD_BYTES).is_empty());
}
