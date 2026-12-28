use std::net::Ipv6Addr;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IpRangeV4 {
    pub start: u32,
    pub end: u32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct IpRangeV6 {
    pub start: [u8; 16],
    pub end: [u8; 16],
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct IpFilterData {
    pub v4: Vec<IpRangeV4>,
    pub v6: Vec<IpRangeV6>,
}

enum ParsedRange {
    V4(IpRangeV4),
    V6(IpRangeV6),
}

fn trim(s: &str) -> &str {
    s.trim_matches(|c| matches!(c, ' ' | '\t' | '\r' | '\n'))
}

fn parse_ipv4_u32(s: &str) -> Option<u32> {
    let s = trim(s);
    let mut result = 0u32;
    let mut count = 0;
    for part in s.split('.') {
        if count >= 4 || part.is_empty() || part.len() > 3 {
            return None;
        }
        let mut val = 0u32;
        for b in part.bytes() {
            if !b.is_ascii_digit() {
                return None;
            }
            val = val * 10 + (b - b'0') as u32;
        }
        if val > 255 {
            return None;
        }
        result = (result << 8) | val;
        count += 1;
    }
    if count == 4 { Some(result) } else { None }
}

fn parse_ipv6_bytes(s: &str) -> Option<[u8; 16]> {
    let s = trim(s);
    if s.is_empty() || !s.contains(':') {
        return None;
    }
    s.parse::<Ipv6Addr>().ok().map(|ip| ip.octets())
}

fn parse_range_or_single(expr: &str) -> Option<ParsedRange> {
    let expr = trim(expr);
    if expr.is_empty() {
        return None;
    }
    if let Some((addr_s, prefix_s)) = expr.split_once('/') {
        let prefix: u32 = trim(prefix_s).parse().ok()?;
        if let Some(base4) = parse_ipv4_u32(addr_s) {
            if prefix > 32 {
                return None;
            }
            if prefix == 0 {
                return Some(ParsedRange::V4(IpRangeV4 {
                    start: 0,
                    end: u32::MAX,
                }));
            }
            let mask = u32::MAX << (32 - prefix);
            let start = base4 & mask;
            return Some(ParsedRange::V4(IpRangeV4 {
                start,
                end: start | !mask,
            }));
        }
        if let Some(base6) = parse_ipv6_bytes(addr_s) {
            if prefix > 128 {
                return None;
            }
            let mut start = base6;
            let mut end = base6;
            for bit in prefix..128 {
                let byte_idx = (bit / 8) as usize;
                let mask = 1u8 << (7 - (bit % 8));
                start[byte_idx] &= !mask;
                end[byte_idx] |= mask;
            }
            return Some(ParsedRange::V6(IpRangeV6 { start, end }));
        }
        return None;
    }

    if let Some((lhs, rhs)) = expr.split_once('-') {
        if let (Some(a4), Some(b4)) = (parse_ipv4_u32(lhs), parse_ipv4_u32(rhs)) {
            return Some(ParsedRange::V4(IpRangeV4 {
                start: a4.min(b4),
                end: a4.max(b4),
            }));
        }
        if let (Some(a6), Some(b6)) = (parse_ipv6_bytes(lhs), parse_ipv6_bytes(rhs)) {
            return Some(ParsedRange::V6(if a6 <= b6 {
                IpRangeV6 { start: a6, end: b6 }
            } else {
                IpRangeV6 { start: b6, end: a6 }
            }));
        }
        return None;
    }

    if let Some(single4) = parse_ipv4_u32(expr) {
        return Some(ParsedRange::V4(IpRangeV4 {
            start: single4,
            end: single4,
        }));
    }
    if let Some(single6) = parse_ipv6_bytes(expr) {
        return Some(ParsedRange::V6(IpRangeV6 {
            start: single6,
            end: single6,
        }));
    }
    None
}

fn parse_line(line: &str) -> Option<ParsedRange> {
    let line = trim(line);
    if line.is_empty() || line.starts_with('#') || line.starts_with("//") || line.starts_with(';') {
        return None;
    }
    if let Some((first, _)) = line.split_once(',')
        && let Some(r) = parse_range_or_single(first)
    {
        return Some(r);
    }
    if let Some(direct) = parse_range_or_single(line) {
        return Some(direct);
    }
    for (idx, ch) in line.char_indices() {
        if ch == ':'
            && let Some(r) = parse_range_or_single(&line[idx + 1..])
        {
            return Some(r);
        }
    }
    None
}

fn is_adjacent_or_overlapping_v6(cur_end: &[u8; 16], next_start: &[u8; 16]) -> bool {
    if next_start <= cur_end {
        return true;
    }
    let mut plus_one = *cur_end;
    let mut carry = true;
    for byte in plus_one.iter_mut().rev() {
        if !carry {
            break;
        }
        if *byte == 0xFF {
            *byte = 0;
        } else {
            *byte += 1;
            carry = false;
        }
    }
    !carry && next_start == &plus_one
}

pub fn finalize(mut data: IpFilterData) -> IpFilterData {
    if !data.v4.is_empty() {
        data.v4.sort_by_key(|r| (r.start, r.end));
        let mut write_idx = 0usize;
        for i in 1..data.v4.len() {
            let next = data.v4[i];
            let cur = &mut data.v4[write_idx];
            if next.start <= cur.end || (cur.end != u32::MAX && next.start == cur.end + 1) {
                cur.end = cur.end.max(next.end);
            } else {
                write_idx += 1;
                data.v4[write_idx] = next;
            }
        }
        data.v4.truncate(write_idx + 1);
    }

    if !data.v6.is_empty() {
        data.v6.sort_by_key(|r| (r.start, r.end));
        let mut write_idx = 0usize;
        for i in 1..data.v6.len() {
            let next = data.v6[i];
            let cur = &mut data.v6[write_idx];
            if is_adjacent_or_overlapping_v6(&cur.end, &next.start) {
                cur.end = cur.end.max(next.end);
            } else {
                write_idx += 1;
                data.v6[write_idx] = next;
            }
        }
        data.v6.truncate(write_idx + 1);
    }
    data
}

pub fn parse(content: &[u8]) -> IpFilterData {
    let text = String::from_utf8_lossy(content);
    let mut data = IpFilterData::default();
    for line in text.split('\n') {
        if let Some(r) = parse_line(line) {
            match r {
                ParsedRange::V4(r4) => data.v4.push(r4),
                ParsedRange::V6(r6) => data.v6.push(r6),
            }
        }
    }
    finalize(data)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_and_merges_p2p_dat_cidr_and_v6() {
        let input = b"# comment\n\
            BadPeer:10.0.0.1-10.0.0.5\n\
            10.0.0.6 - 10.0.0.10 , 000 , emule\n\
            192.168.1.0/24\n\
            Desc:2001:db8::1-2001:db8::5\n\
            2001:db8::6/128\n";
        let data = parse(input);
        assert_eq!(data.v4.len(), 2);
        assert_eq!(
            data.v4[0],
            IpRangeV4 {
                start: 0x0A00_0001,
                end: 0x0A00_000A
            }
        );
        assert_eq!(data.v6.len(), 1);
        assert_eq!(data.v6[0].start[15], 1);
        assert_eq!(data.v6[0].end[15], 6);
    }
}
