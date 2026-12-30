use harbour_core_rs::{ErrorCode, lan::*, peer_codec::IpAddr, proxy::*};

#[test]
fn socks5_greeting_and_auth_preserve_wire_bytes() {
    assert_eq!(encode_socks5_greeting(false), [5, 1, 0]);
    assert_eq!(encode_socks5_greeting(true), [5, 2, 0, 2]);
    assert_eq!(
        encode_socks5_user_pass_auth(b"u", b"\xff").unwrap(),
        [1, 1, b'u', 1, 255]
    );
    assert_eq!(
        encode_socks5_user_pass_auth(&[0; 256], b"")
            .unwrap_err()
            .code,
        ErrorCode::InvalidArgument
    );
    assert_eq!(parse_socks5_method_selection(&[5]).unwrap(), None);
    assert_eq!(parse_socks5_method_selection(&[5, 2, 0]).unwrap(), Some(2));
    assert_eq!(
        parse_socks5_method_selection(&[5, 255]).unwrap_err().code,
        ErrorCode::PermissionDenied
    );
    assert_eq!(parse_socks5_user_pass_reply(&[1]), Ok(false));
    assert_eq!(parse_socks5_user_pass_reply(&[1, 0, 0]), Ok(true));
    assert_eq!(
        parse_socks5_user_pass_reply(&[1, 1]).unwrap_err().code,
        ErrorCode::PermissionDenied
    );
}

#[test]
fn socks5_requests_preserve_typed_ip_and_domain_bytes() {
    let ip = IpAddr::V4([127, 0, 0, 1]);
    assert_eq!(
        encode_socks5_connect_request(b"127.0.0.1", 80, Some(ip)).unwrap(),
        [5, 1, 0, 1, 127, 0, 0, 1, 0, 80]
    );
    assert_eq!(
        encode_socks5_connect_request(b"a\xff", 80, None).unwrap(),
        [5, 1, 0, 3, 2, b'a', 255, 0, 80]
    );
    assert_eq!(
        encode_socks5_connect_request(b"test", 0, None)
            .unwrap_err()
            .code,
        ErrorCode::InvalidArgument
    );
    assert_eq!(
        encode_socks5_udp_associate_request(b"0.0.0.0", 0, Some(IpAddr::V4([0; 4]))).unwrap(),
        [5, 3, 0, 1, 0, 0, 0, 0, 0, 0]
    );
    assert_eq!(
        encode_socks5_udp_datagram(ip, 80, b"hi").unwrap(),
        [0, 0, 0, 1, 127, 0, 0, 1, 0, 80, b'h', b'i']
    );
}

#[test]
fn socks5_connect_rejections_consume_only_complete_replies() {
    let reply = [5, 5, 0, 3, 2, b'a', b'b', 0, 80, 255];
    let mut consumed = 100;
    assert_eq!(
        parse_socks5_connect_reply(&reply[..8], &mut consumed),
        Ok(false)
    );
    assert_eq!(consumed, 0);
    assert_eq!(
        parse_socks5_connect_reply(&reply, &mut consumed)
            .unwrap_err()
            .code,
        ErrorCode::NetworkError
    );
    assert_eq!(consumed, 9);
    assert_eq!(
        parse_socks5_connect_reply(&[5, 0, 0, 9], &mut consumed)
            .unwrap_err()
            .code,
        ErrorCode::ProtocolError
    );
    assert_eq!(consumed, 0);
}

#[test]
fn socks5_udp_decoders_retain_domain_offsets_without_resolving() {
    let reply = [5, 0, 0, 3, 2, b'a', 255, 0, 80, 1];
    assert_eq!(parse_socks5_udp_associate_reply(&reply[..8]).unwrap(), None);
    let packet = parse_socks5_udp_associate_reply(&reply).unwrap().unwrap();
    assert_eq!(packet.addr, Socks5Addr::Domain(5..7));
    assert_eq!(packet.port, 80);
    assert_eq!(packet.consumed, 9);
    let datagram = [0, 0, 0, 3, 2, b'a', 255, 0, 80, 1];
    assert_eq!(parse_socks5_udp_datagram(&datagram).unwrap(), packet);
    assert_eq!(
        parse_socks5_udp_datagram(&[0, 0, 1, 1]).unwrap_err().code,
        ErrorCode::ProtocolError
    );
}

#[test]
fn http_connect_encodes_authority_and_auth_without_losing_bytes() {
    assert_eq!(base64_encode(b"\x00\xff"), b"AP8=");
    assert_eq!(
        encode_http_connect_request(b"::1", 80, b"u", b"p").unwrap(),
        b"CONNECT [::1]:80 HTTP/1.1\r\nHost: [::1]:80\r\nProxy-Authorization: Basic dTpw\r\n\r\n"
    );
    assert_eq!(
        encode_http_connect_request(b"test", 80, b"x\n", b"")
            .unwrap_err()
            .code,
        ErrorCode::InvalidArgument
    );
}

#[test]
fn http_connect_preserves_status_precedence_and_consumption() {
    assert_eq!(parse_http_connect_response(b"HTTP/1.1 200\r\n"), Ok(None));
    assert_eq!(
        parse_http_connect_response(b"HTTP/1.1  200ok\r\n\r\nNEXT"),
        Ok(Some(19))
    );
    assert_eq!(
        parse_http_connect_response(b"HTTP/1.1 407\r\n\r\n")
            .unwrap_err()
            .code,
        ErrorCode::PermissionDenied
    );
    assert_eq!(
        parse_http_connect_response(b"HTTP/1.1 503\r\n\r\n")
            .unwrap_err()
            .code,
        ErrorCode::NetworkError
    );
    assert_eq!(
        parse_http_connect_response(b"HTTP/1.1 +200\r\n\r\n")
            .unwrap_err()
            .code,
        ErrorCode::ProtocolError
    );
    assert_eq!(parse_http_connect_response(&[b'x'; 16_384]), Ok(None));
    assert_eq!(
        parse_http_connect_response(&[b'x'; 16_385])
            .unwrap_err()
            .code,
        ErrorCode::ProtocolError
    );
}

#[test]
fn lsd_preserves_framing_prefix_parsing_multiple_hashes_and_self_suppression() {
    let hash = [0xab; 20];
    assert_eq!(build_lsd_announce_packet(42, &[hash], b"test", true), b"BT-SEARCH * HTTP/1.1\r\nHost: [ff15::efc0:988f]:6771\r\nPort: 42\r\nInfohash: abababababababababababababababababababab\r\ncookie: test\r\n\r\n\r\n");
    let message = b"BT-SEARCH * HTTP/1.1\r\nPoRt: 42 suffix\r\nport: 65536\r\ninFOhash: ABABABABABABABABABABABABABABABABABABABAB\r\nInfohash: invalid\r\nINFOHASH: 0000000000000000000000000000000000000000\r\nCOOKIE: test";
    assert_eq!(
        parse_lsd_announce_packet(message, b"other"),
        Some((42, vec![hash, [0; 20]]))
    );
    assert_eq!(parse_lsd_announce_packet(message, b"test"), None);
    assert_eq!(parse_lsd_announce_packet(&message[1..], b""), None);
}

#[test]
fn natpmp_round_trips_big_endian_fields_and_preserves_error_categories() {
    assert_eq!(
        build_natpmp_map_request(0x1234, 0x5678, 0x9abcdef0, true),
        [0, 2, 0, 0, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0]
    );
    let mut response = [
        0, 130, 0, 0, 1, 2, 3, 4, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0, 99,
    ];
    assert_eq!(
        parse_natpmp_map_response(&response[..15]).unwrap_err().code,
        ErrorCode::ParseError
    );
    assert_eq!(
        parse_natpmp_map_response(&response).unwrap(),
        NatPmpMapping {
            internal_port: 0x1234,
            external_port: 0x5678,
            lifetime_sec: 0x9abcdef0
        }
    );
    response[3] = 2;
    assert_eq!(
        parse_natpmp_map_response(&response).unwrap_err().code,
        ErrorCode::NetworkError
    );
}

#[test]
fn upnp_location_uses_only_case_insensitive_header_names() {
    assert_eq!(parse_upnp_ssdp_location(b"HTTP/1.1 200 OK\r\nX-LOCATION: ignored\r\nlOcAtIoN:\t http://test.invalid/desc.xml \r\n\r\n"), Some("http://test.invalid/desc.xml"));
    assert_eq!(
        parse_upnp_ssdp_location(
            b"HTTP/1.1 200 OK\r\n\r\nLOCATION: http://test.invalid/desc.xml\r\n"
        ),
        None
    );
}

#[test]
fn upnp_control_url_matches_the_service_and_accepts_namespaces() {
    let xml = br#"<root xmlns:d="urn:schemas-upnp-org:device-1-0"><d:service><d:serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</d:serviceType><d:controlURL> relative?x=1&amp;y=2 </d:controlURL></d:service><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:2</serviceType><controlURL>/preferred</controlURL></service></root>"#;
    let base = "http://test.invalid/igd/desc.xml";
    assert_eq!(
        parse_upnp_control_url(xml, base).as_deref(),
        Some("http://test.invalid/preferred")
    );
    let ppp = br#"<root><service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType><controlURL>relative?x=1&amp;y=2</controlURL></service></root>"#;
    assert_eq!(
        parse_upnp_control_url(ppp, base).as_deref(),
        Some("http://test.invalid/igd/relative?x=1&y=2")
    );
    assert_eq!(parse_upnp_control_url(ppp, "invalid-base"), None);
    assert_eq!(parse_upnp_control_url(b"<root><service>", base), None);
    assert_eq!(
        parse_upnp_wanip_v1_control_url(xml, base).as_deref(),
        Some("http://test.invalid/preferred")
    );
    assert_eq!(parse_upnp_wanip_v1_control_url(ppp, base), None);
    let mixed = br#"<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:2</serviceType><controlURL>/v2</controlURL></service><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>v1</controlURL></service></root>"#;
    assert_eq!(
        parse_upnp_wanip_v1_control_url(mixed, base).as_deref(),
        Some("http://test.invalid/v1")
    );
    let v1 = br#"<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>http://test.invalid/control</controlURL></service></root>"#;
    assert_eq!(
        parse_upnp_wanip_v1_control_url(v1, base).as_deref(),
        Some("http://test.invalid/control")
    );
}
