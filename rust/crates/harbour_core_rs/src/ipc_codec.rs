pub const MAX_IPC_PAYLOAD_BYTES: usize = 65_536;
const U32_BYTES: usize = size_of::<u32>();

pub fn encode_ipc_args(args: &[&[u8]], max_bytes: usize) -> Vec<u8> {
    if max_bytes < U32_BYTES {
        return Vec::new();
    }
    let mut payload = vec![0; U32_BYTES];
    let mut count = 0_u32;
    for arg in args {
        let Ok(len) = u32::try_from(arg.len()) else {
            break;
        };
        let Some(end) = payload
            .len()
            .checked_add(U32_BYTES)
            .and_then(|start| start.checked_add(arg.len()))
        else {
            break;
        };
        if end > max_bytes || count == u32::MAX {
            break;
        }
        payload.extend_from_slice(&len.to_le_bytes());
        payload.extend_from_slice(arg);
        count += 1;
    }
    payload[..U32_BYTES].copy_from_slice(&count.to_le_bytes());
    payload
}

fn read_u32(bytes: &mut &[u8]) -> Option<u32> {
    let (raw, rest) = bytes.split_first_chunk()?;
    *bytes = rest;
    Some(u32::from_le_bytes(*raw))
}

fn try_decode(mut payload: &[u8], max_bytes: usize) -> Option<Vec<Vec<u8>>> {
    if payload.len() > max_bytes {
        return None;
    }
    let count = usize::try_from(read_u32(&mut payload)?).ok()?;
    if count > payload.len() / U32_BYTES {
        return None;
    }
    let mut args = Vec::with_capacity(count);
    for _ in 0..count {
        let len = usize::try_from(read_u32(&mut payload)?).ok()?;
        let (arg, rest) = payload.split_at_checked(len)?;
        args.push(arg.to_vec());
        payload = rest;
    }
    payload.is_empty().then_some(args)
}

pub fn decode_ipc_args(payload: &[u8], max_bytes: usize) -> Vec<Vec<u8>> {
    try_decode(payload, max_bytes).unwrap_or_default()
}
