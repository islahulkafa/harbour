#[derive(Debug, Clone, Copy)]
pub struct Rc4State {
    pub sbox: [u8; 256],
    pub i: u8,
    pub j: u8,
}

impl Rc4State {
    pub fn new(key: &[u8]) -> Self {
        let mut sbox = [0u8; 256];
        for (idx, slot) in sbox.iter_mut().enumerate() {
            *slot = idx as u8;
        }
        if !key.is_empty() {
            let mut j = 0u8;
            for idx in 0..256 {
                j = j.wrapping_add(sbox[idx]).wrapping_add(key[idx % key.len()]);
                sbox.swap(idx, j as usize);
            }
        }
        Self { sbox, i: 0, j: 0 }
    }

    #[inline]
    fn next_byte(&mut self) -> u8 {
        self.i = self.i.wrapping_add(1);
        let si = self.sbox[self.i as usize];
        self.j = self.j.wrapping_add(si);
        self.sbox.swap(self.i as usize, self.j as usize);
        let idx = self.sbox[self.i as usize].wrapping_add(self.sbox[self.j as usize]);
        self.sbox[idx as usize]
    }

    pub fn discard(&mut self, count: usize) {
        for _ in 0..count {
            let _ = self.next_byte();
        }
    }

    pub fn apply_in_place(&mut self, data: &mut [u8]) {
        for b in data.iter_mut() {
            *b ^= self.next_byte();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn matches_rfc6229_keystream_and_symmetric_decrypt() {
        let key = [0x01, 0x02, 0x03, 0x04, 0x05];
        let mut enc = Rc4State::new(&key);
        let mut buf = [0u8; 16];
        enc.apply_in_place(&mut buf);
        let hex: String = buf.iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(hex, "b2396305f03dc027ccc3524a0a1118a8");

        let mut enc2 = Rc4State::new(&key);
        enc2.discard(1024);
        let original = [0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE, 0xBA, 0xBE];
        let mut payload = original;
        enc2.apply_in_place(&mut payload);
        assert_ne!(payload, original);

        let mut dec2 = Rc4State::new(&key);
        dec2.discard(1024);
        dec2.apply_in_place(&mut payload);
        assert_eq!(payload, original);
    }
}
