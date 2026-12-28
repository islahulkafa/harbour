use crate::error::{Error, ErrorCode, Result};

pub const UTP_HEADER_SIZE: usize = 20;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct UtpHeader {
    pub pkt_type: u8,
    pub version: u8,
    pub extension: u8,
    pub connection_id: u16,
    pub timestamp_us: u32,
    pub timestamp_diff_us: u32,
    pub wnd_size: u32,
    pub seq_nr: u16,
    pub ack_nr: u16,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UtpDecoded {
    pub header: UtpHeader,
    pub sack_bitmask: Vec<u8>,
    pub payload_offset: usize,
    pub payload_len: usize,
}

pub fn is_likely_utp_packet(data: &[u8]) -> bool {
    if data.len() < UTP_HEADER_SIZE {
        return false;
    }
    let ver = data[0] & 0x0F;
    let pkt_type = (data[0] >> 4) & 0x0F;
    ver == 1 && pkt_type <= 4
}

pub fn encode_utp_packet(header: &UtpHeader, sack_bitmask: &[u8], payload: &[u8]) -> Vec<u8> {
    let has_sack = !sack_bitmask.is_empty();
    let ext_len = if has_sack { 2 + sack_bitmask.len() } else { 0 };
    let mut out = Vec::with_capacity(UTP_HEADER_SIZE + ext_len + payload.len());
    out.push(((header.pkt_type & 0x0F) << 4) | (header.version & 0x0F));
    out.push(if has_sack { 1 } else { header.extension });
    out.extend_from_slice(&header.connection_id.to_be_bytes());
    out.extend_from_slice(&header.timestamp_us.to_be_bytes());
    out.extend_from_slice(&header.timestamp_diff_us.to_be_bytes());
    out.extend_from_slice(&header.wnd_size.to_be_bytes());
    out.extend_from_slice(&header.seq_nr.to_be_bytes());
    out.extend_from_slice(&header.ack_nr.to_be_bytes());
    if has_sack {
        out.push(0);
        out.push(sack_bitmask.len() as u8);
        out.extend_from_slice(sack_bitmask);
    }
    out.extend_from_slice(payload);
    out
}

pub fn decode_utp_packet(data: &[u8]) -> Result<UtpDecoded> {
    if data.len() < UTP_HEADER_SIZE {
        return Err(Error::parse("uTP packet shorter than 20 bytes"));
    }
    let raw_type = (data[0] >> 4) & 0x0F;
    let version = data[0] & 0x0F;
    if version != 1 || raw_type > 4 {
        return Err(Error::new(
            ErrorCode::ProtocolError,
            "Invalid uTP version or packet type",
        ));
    }

    let header = UtpHeader {
        pkt_type: raw_type,
        version,
        extension: data[1],
        connection_id: u16::from_be_bytes([data[2], data[3]]),
        timestamp_us: u32::from_be_bytes([data[4], data[5], data[6], data[7]]),
        timestamp_diff_us: u32::from_be_bytes([data[8], data[9], data[10], data[11]]),
        wnd_size: u32::from_be_bytes([data[12], data[13], data[14], data[15]]),
        seq_nr: u16::from_be_bytes([data[16], data[17]]),
        ack_nr: u16::from_be_bytes([data[18], data[19]]),
    };

    let mut pos = UTP_HEADER_SIZE;
    let mut next_ext = header.extension;
    let mut sack_bitmask = Vec::new();
    while next_ext != 0 {
        if pos + 2 > data.len() {
            return Err(Error::parse("Truncated uTP extension header"));
        }
        let ext_next = data[pos];
        let ext_len = data[pos + 1] as usize;
        pos += 2;
        if ext_len > data.len() - pos {
            return Err(Error::parse("Truncated uTP extension payload"));
        }
        if next_ext == 1 {
            sack_bitmask = data[pos..pos + ext_len].to_vec();
        }
        pos += ext_len;
        next_ext = ext_next;
    }

    Ok(UtpDecoded {
        header,
        sack_bitmask,
        payload_offset: pos,
        payload_len: data.len() - pos,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trips_utp_packet_with_sack() {
        let hdr = UtpHeader {
            pkt_type: 0,
            version: 1,
            extension: 0,
            connection_id: 0x1234,
            timestamp_us: 1000,
            timestamp_diff_us: 200,
            wnd_size: 65536,
            seq_nr: 7,
            ack_nr: 6,
        };
        let sack = [0x01, 0x05];
        let payload = b"hello utp";
        let enc = encode_utp_packet(&hdr, &sack, payload);
        assert!(is_likely_utp_packet(&enc));
        let dec = decode_utp_packet(&enc).unwrap();
        assert_eq!(dec.header.connection_id, 0x1234);
        assert_eq!(dec.sack_bitmask, sack);
        assert_eq!(
            &enc[dec.payload_offset..dec.payload_offset + dec.payload_len],
            payload
        );
    }
}
