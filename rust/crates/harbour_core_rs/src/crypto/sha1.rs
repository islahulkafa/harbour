use sha1::compress;
use sha1::digest::generic_array::GenericArray;

pub type Sha1Hash = [u8; 20];

const INIT_STATE: [u32; 5] = [
    0x6745_2301,
    0xEFCD_AB89,
    0x98BA_DCFE,
    0x1032_5476,
    0xC3D2_E1F0,
];

#[derive(Debug, Clone, Copy)]
pub struct Sha1State {
    pub state: [u32; 5],
    pub buffer: [u8; 64],
    pub total_bits: u64,
    pub buffer_used: usize,
}

impl Default for Sha1State {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha1State {
    pub const fn new() -> Self {
        Self {
            state: INIT_STATE,
            buffer: [0u8; 64],
            total_bits: 0,
            buffer_used: 0,
        }
    }

    pub fn update(&mut self, mut data: &[u8]) {
        self.total_bits = self.total_bits.wrapping_add((data.len() as u64) << 3);
        if self.buffer_used > 0 {
            let take = (64 - self.buffer_used).min(data.len());
            self.buffer[self.buffer_used..self.buffer_used + take].copy_from_slice(&data[..take]);
            self.buffer_used += take;
            data = &data[take..];
            if self.buffer_used == 64 {
                compress(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);
                self.buffer_used = 0;
            }
        }
        while data.len() >= 64 {
            let (block, rest) = data.split_at(64);
            compress(&mut self.state, &[*GenericArray::from_slice(block)]);
            data = rest;
        }
        if !data.is_empty() {
            self.buffer[..data.len()].copy_from_slice(data);
            self.buffer_used = data.len();
        }
    }

    pub fn finalize(&mut self) -> Sha1Hash {
        self.buffer[self.buffer_used] = 0x80;
        self.buffer_used += 1;
        if self.buffer_used > 56 {
            self.buffer[self.buffer_used..64].fill(0);
            compress(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);
            self.buffer_used = 0;
        }
        self.buffer[self.buffer_used..56].fill(0);
        self.buffer[56..64].copy_from_slice(&self.total_bits.to_be_bytes());
        compress(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);

        let mut out = [0u8; 20];
        for (i, word) in self.state.iter().enumerate() {
            out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
        }
        out
    }
}

pub fn sha1_digest(data: &[u8]) -> Sha1Hash {
    let mut s = Sha1State::new();
    s.update(data);
    s.finalize()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn to_hex(bytes: &[u8]) -> String {
        bytes.iter().map(|b| format!("{b:02x}")).collect()
    }

    #[test]
    fn matches_rfc3174_vectors() {
        assert_eq!(
            to_hex(&sha1_digest(b"")),
            "da39a3ee5e6b4b0d3255bfef95601890afd80709"
        );
        assert_eq!(
            to_hex(&sha1_digest(b"abc")),
            "a9993e364706816aba3e25717850c26c9cd0d89d"
        );
        assert_eq!(
            to_hex(&sha1_digest(
                b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"
            )),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1"
        );
        let million_a = vec![b'a'; 1_000_000];
        assert_eq!(
            to_hex(&sha1_digest(&million_a)),
            "34aa973cd4c4daa4f61eeb2bdbad27316534016f"
        );
    }
}
