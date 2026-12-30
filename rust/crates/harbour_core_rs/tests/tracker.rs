use harbour_core_rs::ErrorCode;
use harbour_core_rs::tracker::{
    build_udp_connect_request, derive_http_scrape_url, parse_http_scrape_response,
    parse_http_tracker_response, parse_udp_announce_response,
};

#[test]
fn http_scrape_url_preserves_raw_query_and_fragment() {
    assert_eq!(
        derive_http_scrape_url(b"https://tracker.example/a/announce?k=1#frag"),
        Some(b"https://tracker.example/a/scrape?k=1#frag".to_vec()),
    );
    assert_eq!(
        derive_http_scrape_url(b"https://tracker.example/a/announce.php"),
        None
    );
}

#[test]
fn http_scrape_missing_hash_keeps_not_found_status() {
    let error = parse_http_scrape_response(b"d5:filesdee", &[1; 20]).unwrap_err();
    assert_eq!(error.code, ErrorCode::NotFound);
}

#[test]
fn tracker_announce_reads_compact_peers_and_defaults() {
    let response = parse_http_tracker_response(b"d5:peers6:\x7f\0\0\x01\x1a\xe1e").unwrap();
    assert_eq!(response.peers.len(), 1);
    assert_eq!(response.peers[0].port, 6881);
    assert_eq!(response.interval_sec, 1800);
    assert_eq!(response.min_interval_sec, 60);
}

#[test]
fn udp_connect_request_is_network_order() {
    assert_eq!(
        build_udp_connect_request(0x12345678),
        [
            0, 0, 4, 23, 39, 16, 25, 128, 0, 0, 0, 0, 0x12, 0x34, 0x56, 0x78
        ],
    );
}

#[test]
fn udp_announce_keeps_transaction_and_family_semantics() {
    let packet = [
        0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 4, 127, 0, 0, 1, 0x1a, 0xe1,
    ];
    let response = parse_udp_announce_response(&packet, 2, false).unwrap();
    assert_eq!(response.interval_sec, 1);
    assert_eq!(response.leechers, 3);
    assert_eq!(response.seeders, 4);
    assert_eq!(response.peers[0].port, 6881);
    assert!(
        parse_udp_announce_response(&packet, 2, true)
            .unwrap()
            .peers
            .is_empty()
    );
    assert_eq!(
        parse_udp_announce_response(&packet, 3, false)
            .unwrap_err()
            .code,
        ErrorCode::ProtocolError
    );
}
