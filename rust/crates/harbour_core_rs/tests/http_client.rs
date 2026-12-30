use harbour_core_rs::ErrorCode;
use harbour_core_rs::http_client::{parse_http_response, parse_retry_after_seconds};

#[test]
fn response_keeps_last_header_and_preserves_non_utf8_values() {
    let parsed = parse_http_response(
        b"HTTP/1.1 206 Partial Content\r\nX-Test: old\r\nx-TEST: \tx\xff\t\r\nContent-Length: 9\r\n\r\nabc",
        32,
    ).unwrap();
    assert_eq!(parsed.status_code, 206);
    assert_eq!(parsed.headers.get(b"x-test".as_slice()).unwrap(), b"x\xff");
    assert_eq!(parsed.body, b"abc");
}

#[test]
fn chunked_response_accepts_final_payload_at_end_of_input() {
    let raw = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n3;test=yes\r\nabc";
    assert_eq!(parse_http_response(raw, 3).unwrap().body, b"abc");
    assert_eq!(
        parse_http_response(raw, 2).unwrap_err().code,
        ErrorCode::OutOfRange
    );
}

#[test]
fn deflate_response_accepts_raw_stream_without_zlib_wrapper() {
    let response = b"HTTP/1.1 200 OK\r\nContent-Encoding: deflate\r\n\r\n\x01\x03\x00\xfc\xffabc";
    assert_eq!(parse_http_response(response, 32).unwrap().body, b"abc");
}

#[test]
fn retry_after_accepts_only_complete_decimal_delta_seconds() {
    assert_eq!(parse_retry_after_seconds(b"\t 42 \t"), Some(42));
    for value in [b"+42".as_slice(), b"42x", b"4294967296", b"42\r"] {
        assert_eq!(parse_retry_after_seconds(value), None);
    }
}
