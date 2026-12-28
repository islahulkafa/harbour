use sha2::compress256;
use sha2::digest::generic_array::GenericArray;

pub type Sha256Hash = [u8; 32];

const INIT_STATE: [u32; 8] = [
    0x6A09_E667,
    0xBB67_AE85,
    0x3C6E_F372,
    0xA54F_F53A,
    0x510E_527F,
    0x9B05_688C,
    0x1F83_D9AB,
    0x5BE0_CD19,
];

#[derive(Debug, Clone, Copy)]
pub struct Sha256State {
    pub state: [u32; 8],
    pub buffer: [u8; 64],
    pub total_bits: u64,
    pub buffer_used: usize,
}

impl Default for Sha256State {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha256State {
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
                compress256(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);
                self.buffer_used = 0;
            }
        }
        while data.len() >= 64 {
            let (block, rest) = data.split_at(64);
            compress256(&mut self.state, &[*GenericArray::from_slice(block)]);
            data = rest;
        }
        if !data.is_empty() {
            self.buffer[..data.len()].copy_from_slice(data);
            self.buffer_used = data.len();
        }
    }

    pub fn finalize(&mut self) -> Sha256Hash {
        self.buffer[self.buffer_used] = 0x80;
        self.buffer_used += 1;
        if self.buffer_used > 56 {
            self.buffer[self.buffer_used..64].fill(0);
            compress256(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);
            self.buffer_used = 0;
        }
        self.buffer[self.buffer_used..56].fill(0);
        self.buffer[56..64].copy_from_slice(&self.total_bits.to_be_bytes());
        compress256(&mut self.state, &[*GenericArray::from_slice(&self.buffer)]);

        let mut out = [0u8; 32];
        for (i, word) in self.state.iter().enumerate() {
            out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
        }
        out
    }
}

pub fn sha256_digest(data: &[u8]) -> Sha256Hash {
    let mut s = Sha256State::new();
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
    fn matches_fips180_vectors() {
        assert_eq!(
            to_hex(&sha256_digest(b"")),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
        assert_eq!(
            to_hex(&sha256_digest(b"abc")),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        assert_eq!(
            to_hex(&sha256_digest(
                b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"
            )),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
        );
        let million_a = vec![b'a'; 1_000_000];
        assert_eq!(
            to_hex(&sha256_digest(&million_a)),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"
        );
    }
}
