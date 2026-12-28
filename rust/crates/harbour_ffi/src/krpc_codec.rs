use std::mem::ManuallyDrop;
use std::panic::{AssertUnwindSafe, catch_unwind};

use harbour_core_rs::Error;
use harbour_core_rs::krpc_codec::{
    DhtNodeInfo, Endpoint, build_announce_peer_query, build_error_response, build_find_node_query,
    build_find_node_response, build_get_peers_query, build_get_peers_response, build_ping_query,
    build_ping_response, parse,
};

use crate::{
    HarbourDhtNodeInfo, HarbourEndpoint, HarbourFfiBytes, HarbourFfiStatus, HarbourIpAddr,
    harbour_rs_free_bytes, slice_from_raw, status_from_code, write_error, write_panic_error,
};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HarbourKrpcMessage {
    pub msg_type: u8,
    pub transaction_id: HarbourFfiBytes,
    pub method: HarbourFfiBytes,
    pub sender_id: [u8; 20],
    pub target_or_info_hash: [u8; 20],
    pub announce_port: u16,
    pub implied_port: bool,
    pub token: HarbourFfiBytes,
    pub peers: *mut HarbourEndpoint,
    pub peers_len: usize,
    pub peers_cap: usize,
    pub nodes: *mut HarbourDhtNodeInfo,
    pub nodes_len: usize,
    pub nodes_cap: usize,
    pub has_want: bool,
    pub want_v4: bool,
    pub want_v6: bool,
    pub scrape: bool,
    pub seed: bool,
    pub read_only: bool,
    pub has_external_ip: bool,
    pub external_ip: HarbourIpAddr,
    pub has_bf_seeders: bool,
    pub bf_seeders: [u8; 256],
    pub has_bf_peers: bool,
    pub bf_peers: [u8; 256],
    pub error_code: i64,
    pub error_message: HarbourFfiBytes,
}

unsafe fn read_id20(ptr: *const u8) -> Option<[u8; 20]> {
    if ptr.is_null() {
        return None;
    }
    let mut id = [0u8; 20];
    unsafe {
        std::ptr::copy_nonoverlapping(ptr, id.as_mut_ptr(), 20);
    }
    Some(id)
}

unsafe fn read_bf256(ptr: *const u8) -> Option<[u8; 256]> {
    if ptr.is_null() {
        return None;
    }
    let mut bf = [0u8; 256];
    unsafe {
        std::ptr::copy_nonoverlapping(ptr, bf.as_mut_ptr(), 256);
    }
    Some(bf)
}

unsafe fn read_opt_ep(ptr: *const HarbourEndpoint) -> Option<Endpoint> {
    if ptr.is_null() {
        return None;
    }
    let ep = unsafe { *ptr };
    Some(Endpoint {
        ip: ep.ip.to_core(),
        port: ep.port,
    })
}

unsafe fn read_nodes(ptr: *const HarbourDhtNodeInfo, len: usize) -> Option<Vec<DhtNodeInfo>> {
    let slice = unsafe { slice_from_raw(ptr, len) }?;
    Some(
        slice
            .iter()
            .map(|n| DhtNodeInfo {
                id: n.id,
                ep: Endpoint {
                    ip: n.ep.ip.to_core(),
                    port: n.ep.port,
                },
            })
            .collect(),
    )
}

unsafe fn read_peers(ptr: *const HarbourEndpoint, len: usize) -> Option<Vec<Endpoint>> {
    let slice = unsafe { slice_from_raw(ptr, len) }?;
    Some(
        slice
            .iter()
            .map(|e| Endpoint {
                ip: e.ip.to_core(),
                port: e.port,
            })
            .collect(),
    )
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_free_krpc_message(msg: HarbourKrpcMessage) {
    unsafe {
        harbour_rs_free_bytes(msg.transaction_id);
        harbour_rs_free_bytes(msg.method);
        harbour_rs_free_bytes(msg.token);
        harbour_rs_free_bytes(msg.error_message);
        if !msg.peers.is_null() && msg.peers_cap > 0 {
            drop(Vec::from_raw_parts(msg.peers, msg.peers_len, msg.peers_cap));
        }
        if !msg.nodes.is_null() && msg.nodes_cap > 0 {
            drop(Vec::from_raw_parts(msg.nodes, msg.nodes_len, msg.nodes_cap));
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_parse(
    data: *const u8,
    len: usize,
    out_msg: *mut HarbourKrpcMessage,
    out_error: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if out_msg.is_null() {
            return Err(Error::invalid_argument("out_msg pointer is null"));
        }
        let Some(slice) = (unsafe { slice_from_raw(data, len) }) else {
            return Err(Error::invalid_argument("data pointer is null"));
        };
        let parsed = parse(slice)?;

        let peers: Vec<HarbourEndpoint> = parsed
            .peers
            .into_iter()
            .map(|ep| HarbourEndpoint {
                ip: HarbourIpAddr::from_core(ep.ip),
                port: ep.port,
            })
            .collect();
        let mut peers_md = ManuallyDrop::new(peers);

        let nodes: Vec<HarbourDhtNodeInfo> = parsed
            .nodes
            .into_iter()
            .map(|n| HarbourDhtNodeInfo {
                id: n.id,
                ep: HarbourEndpoint {
                    ip: HarbourIpAddr::from_core(n.ep.ip),
                    port: n.ep.port,
                },
            })
            .collect();
        let mut nodes_md = ManuallyDrop::new(nodes);

        let (has_external_ip, external_ip) = match parsed.external_ip {
            Some(ip) => (true, HarbourIpAddr::from_core(ip)),
            None => (false, HarbourIpAddr::zero()),
        };
        let (has_bf_seeders, bf_seeders) = match parsed.bf_seeders {
            Some(bf) => (true, bf),
            None => (false, [0u8; 256]),
        };
        let (has_bf_peers, bf_peers) = match parsed.bf_peers {
            Some(bf) => (true, bf),
            None => (false, [0u8; 256]),
        };

        unsafe {
            *out_msg = HarbourKrpcMessage {
                msg_type: parsed.msg_type as u8,
                transaction_id: HarbourFfiBytes::from_vec(parsed.transaction_id),
                method: HarbourFfiBytes::from_vec(parsed.method),
                sender_id: parsed.sender_id,
                target_or_info_hash: parsed.target_or_info_hash,
                announce_port: parsed.announce_port,
                implied_port: parsed.implied_port,
                token: HarbourFfiBytes::from_vec(parsed.token),
                peers: peers_md.as_mut_ptr(),
                peers_len: peers_md.len(),
                peers_cap: peers_md.capacity(),
                nodes: nodes_md.as_mut_ptr(),
                nodes_len: nodes_md.len(),
                nodes_cap: nodes_md.capacity(),
                has_want: parsed.has_want,
                want_v4: parsed.want_v4,
                want_v6: parsed.want_v6,
                scrape: parsed.scrape,
                seed: parsed.seed,
                read_only: parsed.read_only,
                has_external_ip,
                external_ip,
                has_bf_seeders,
                bf_seeders,
                has_bf_peers,
                bf_peers,
                error_code: parsed.error_code,
                error_message: HarbourFfiBytes::from_vec(parsed.error_message),
            };
        }
        Ok(())
    }));

    match result {
        Ok(Ok(())) => HarbourFfiStatus::Ok,
        Ok(Err(err)) => {
            unsafe {
                write_error(out_error, &err);
            }
            status_from_code(err.code)
        }
        Err(_) => {
            unsafe {
                write_panic_error(out_error);
            }
            HarbourFfiStatus::InternalFault
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_ping_query(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    read_only: bool,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_ping_query(tx, &sid, read_only));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_find_node_query(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    target: *const u8,
    want_v4: bool,
    want_v6: bool,
    read_only: bool,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(tgt) = (unsafe { read_id20(target) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_find_node_query(
                tx, &sid, &tgt, want_v4, want_v6, read_only,
            ));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_get_peers_query(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    info_hash: *const u8,
    want_v4: bool,
    want_v6: bool,
    scrape: bool,
    read_only: bool,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(ih) = (unsafe { read_id20(info_hash) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_get_peers_query(
                tx, &sid, &ih, want_v4, want_v6, scrape, read_only,
            ));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_announce_peer_query(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    info_hash: *const u8,
    port: u16,
    token: *const u8,
    token_len: usize,
    implied_port: bool,
    want_v4: bool,
    want_v6: bool,
    seed: bool,
    read_only: bool,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(ih) = (unsafe { read_id20(info_hash) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(tok) = (unsafe { slice_from_raw(token, token_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_announce_peer_query(
                tx,
                &sid,
                &ih,
                port,
                tok,
                implied_port,
                want_v4,
                want_v6,
                seed,
                read_only,
            ));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_ping_response(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    external_ep: *const HarbourEndpoint,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let ext = unsafe { read_opt_ep(external_ep) };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_ping_response(tx, &sid, ext.as_ref()));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_find_node_response(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    nodes: *const HarbourDhtNodeInfo,
    nodes_len: usize,
    include_v4: bool,
    include_v6: bool,
    external_ep: *const HarbourEndpoint,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(node_vec) = (unsafe { read_nodes(nodes, nodes_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let ext = unsafe { read_opt_ep(external_ep) };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_find_node_response(
                tx,
                &sid,
                &node_vec,
                include_v4,
                include_v6,
                ext.as_ref(),
            ));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_get_peers_response(
    tx_id: *const u8,
    tx_id_len: usize,
    self_id: *const u8,
    token: *const u8,
    token_len: usize,
    peers: *const HarbourEndpoint,
    peers_len: usize,
    nodes: *const HarbourDhtNodeInfo,
    nodes_len: usize,
    include_v4: bool,
    include_v6: bool,
    external_ep: *const HarbourEndpoint,
    bf_seeders_256: *const u8,
    bf_peers_256: *const u8,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(sid) = (unsafe { read_id20(self_id) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(tok) = (unsafe { slice_from_raw(token, token_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(peer_vec) = (unsafe { read_peers(peers, peers_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(node_vec) = (unsafe { read_nodes(nodes, nodes_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let ext = unsafe { read_opt_ep(external_ep) };
        let bf_s = unsafe { read_bf256(bf_seeders_256) };
        let bf_p = unsafe { read_bf256(bf_peers_256) };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_get_peers_response(
                tx,
                &sid,
                tok,
                &peer_vec,
                &node_vec,
                include_v4,
                include_v6,
                ext.as_ref(),
                bf_s.as_ref(),
                bf_p.as_ref(),
            ));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn harbour_rs_krpc_build_error_response(
    tx_id: *const u8,
    tx_id_len: usize,
    code: i64,
    msg: *const u8,
    msg_len: usize,
    out_bytes: *mut HarbourFfiBytes,
) -> HarbourFfiStatus {
    catch_unwind(AssertUnwindSafe(|| {
        if out_bytes.is_null() {
            return HarbourFfiStatus::InvalidArgument;
        }
        let Some(tx) = (unsafe { slice_from_raw(tx_id, tx_id_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        let Some(m) = (unsafe { slice_from_raw(msg, msg_len) }) else {
            return HarbourFfiStatus::InvalidArgument;
        };
        unsafe {
            *out_bytes = HarbourFfiBytes::from_vec(build_error_response(tx, code, m));
        }
        HarbourFfiStatus::Ok
    }))
    .unwrap_or(HarbourFfiStatus::InternalFault)
}
