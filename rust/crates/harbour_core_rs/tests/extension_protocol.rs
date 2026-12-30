use harbour_core_rs::extension_protocol::{parse_extended_handshake, parse_metadata_message};

#[test]
fn metadata_data_keeps_binary_suffix() {
    let packet = b"d8:msg_typei1e5:piecei2e10:total_sizei32771ee\0e\xff";
    let message = parse_metadata_message(packet).unwrap();
    assert_eq!(message.kind, 1);
    assert_eq!(message.piece, 2);
    assert_eq!(message.total_size, 32771);
    assert_eq!(message.data, b"\0e\xff");
}

#[test]
fn handshake_accepts_binary_client_name_and_clamps_request_queue() {
    let packet = b"d1:v2:x\xff4:reqqi4000e1:md11:ut_metadatai1eee";
    let handshake = parse_extended_handshake(packet).unwrap();
    assert_eq!(handshake.client_version, b"x\xff");
    assert_eq!(handshake.reqq, Some(2000));
    assert_eq!(handshake.ut_metadata_id, Some(1));
}
