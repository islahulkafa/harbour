use std::mem::MaybeUninit;

use crate::{
    HarbourFfiByteView, HarbourFfiBytes, HarbourFfiStatus, harbour_rs_free_bytes,
    lan::{harbour_rs_lsd_parse, harbour_rs_natpmp_parse},
    proxy::{
        harbour_rs_socks5_auth_parse, harbour_rs_socks5_connect_parse,
        harbour_rs_socks5_method_parse, harbour_rs_socks5_udp_associate_parse,
    },
};

fn view(data: &[u8]) -> HarbourFfiByteView {
    HarbourFfiByteView {
        data: data.as_ptr(),
        len: data.len(),
    }
}

#[test]
fn connect_ffi_writes_consumption_even_on_rejection() {
    let mut used = MaybeUninit::uninit();
    let mut error = HarbourFfiBytes::empty();
    let data = [5, 5, 0, 1, 127, 0, 0, 1, 0, 80];
    unsafe {
        assert_eq!(
            harbour_rs_socks5_connect_parse(view(&data[..9]), used.as_mut_ptr(), &mut error),
            HarbourFfiStatus::Ok
        );
        assert_eq!(used.assume_init(), 0);
        assert_eq!(
            harbour_rs_socks5_connect_parse(view(&data), used.as_mut_ptr(), &mut error),
            HarbourFfiStatus::NetworkError
        );
        assert_eq!(used.assume_init(), 10);
        harbour_rs_free_bytes(error);
    }
}

#[test]
fn associate_ffi_keeps_domain_metadata_on_framed_rejection() {
    let mut packet = MaybeUninit::uninit();
    let data = [5, 5, 0, 3, 0, 0, 80];
    unsafe {
        assert_eq!(
            harbour_rs_socks5_udp_associate_parse(
                view(&data),
                packet.as_mut_ptr(),
                std::ptr::null_mut()
            ),
            HarbourFfiStatus::NetworkError
        );
    }
    let packet = unsafe { packet.assume_init() };
    assert_eq!(
        (packet.domain_offset, packet.domain_len, packet.consumed),
        (5, 0, 7)
    );
    assert_eq!(packet.endpoint.port, 80);
}

#[test]
fn lan_ffi_validates_slice_and_outputs() {
    let mut mapping = Default::default();
    let mut hashes = HarbourFfiBytes::empty();
    unsafe {
        assert_eq!(
            harbour_rs_natpmp_parse(view(&[]), &mut mapping, std::ptr::null_mut()),
            HarbourFfiStatus::ParseError
        );
        assert_eq!(
            harbour_rs_lsd_parse(view(&[]), view(&[]), std::ptr::null_mut(), &mut hashes),
            HarbourFfiStatus::InvalidArgument
        );
        harbour_rs_free_bytes(hashes);
    }
}

#[test]
fn parsers_initialize_output_only_storage() {
    let mut consumed = MaybeUninit::uninit();
    let mut method = MaybeUninit::uninit();
    let mut port = MaybeUninit::uninit();
    let mut hashes = MaybeUninit::uninit();
    unsafe {
        assert_eq!(
            harbour_rs_socks5_method_parse(
                view(&[5, 0]),
                method.as_mut_ptr(),
                consumed.as_mut_ptr(),
                std::ptr::null_mut()
            ),
            HarbourFfiStatus::Ok
        );
        assert_eq!(method.assume_init(), 0);
        assert_eq!(consumed.assume_init(), 2);
        assert_eq!(
            harbour_rs_socks5_auth_parse(
                view(&[1, 1]),
                consumed.as_mut_ptr(),
                std::ptr::null_mut()
            ),
            HarbourFfiStatus::PermissionDenied
        );
        assert_eq!(consumed.assume_init(), 0);
        assert_eq!(
            harbour_rs_lsd_parse(view(&[]), view(&[]), port.as_mut_ptr(), hashes.as_mut_ptr()),
            HarbourFfiStatus::Ok
        );
        assert_eq!(port.assume_init(), 0);
        harbour_rs_free_bytes(hashes.assume_init());
    }
}
