use std::io::Read;

use flate2::read::{DeflateDecoder, GzDecoder, ZlibDecoder};

use crate::error::{Error, Result};

pub const DEFAULT_MAX_INFLATE_BYTES: usize = 16 * 1024 * 1024;

fn read_bounded<R: Read>(mut reader: R, max_output_bytes: usize) -> Result<Vec<u8>> {
    let limit = (max_output_bytes as u64).saturating_add(1);
    let mut out = Vec::new();
    let mut take = (&mut reader).take(limit);
    take.read_to_end(&mut out)
        .map_err(|e| Error::parse(format!("Decompression failed: {e}")))?;

    if out.len() > max_output_bytes {
        return Err(Error::out_of_range(
            "Decompressed output exceeds maximum allowed bytes",
        ));
    }
    Ok(out)
}

pub fn inflate_raw(input: &[u8], max_output_bytes: usize) -> Result<Vec<u8>> {
    let decoder = DeflateDecoder::new(input);
    read_bounded(decoder, max_output_bytes)
}

pub fn inflate_zlib(input: &[u8], max_output_bytes: usize) -> Result<Vec<u8>> {
    if input.len() < 6 {
        return Err(Error::parse("Truncated zlib stream"));
    }
    let cmf = input[0];
    let flg = input[1];
    if (cmf & 0x0F) != 8 || (((cmf as u32) * 256 + (flg as u32)) % 31) != 0 {
        return Err(Error::parse("Invalid zlib header"));
    }
    if (flg & 0x20) != 0 {
        return Err(Error::invalid_argument(
            "Unsupported zlib preset dictionary",
        ));
    }
    let decoder = ZlibDecoder::new(input);
    read_bounded(decoder, max_output_bytes)
}

pub fn inflate_gzip(input: &[u8], max_output_bytes: usize) -> Result<Vec<u8>> {
    if input.len() < 18 {
        return Err(Error::parse("Truncated gzip stream"));
    }
    if input[0] != 0x1F || input[1] != 0x8B || input[2] != 0x08 {
        return Err(Error::parse("Invalid gzip magic/method"));
    }
    let decoder = GzDecoder::new(input);
    read_bounded(decoder, max_output_bytes)
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::Compression;
    use flate2::write::{DeflateEncoder, GzEncoder, ZlibEncoder};
    use std::io::Write;

    #[test]
    fn round_trips_raw_zlib_and_gzip() {
        let payload = b"Harbour BitTorrent Rust inflate test payload".repeat(32);

        let mut raw_enc = DeflateEncoder::new(Vec::new(), Compression::default());
        raw_enc.write_all(&payload).unwrap();
        let raw_bytes = raw_enc.finish().unwrap();
        assert_eq!(
            inflate_raw(&raw_bytes, DEFAULT_MAX_INFLATE_BYTES).unwrap(),
            payload
        );

        let mut z_enc = ZlibEncoder::new(Vec::new(), Compression::default());
        z_enc.write_all(&payload).unwrap();
        let z_bytes = z_enc.finish().unwrap();
        assert_eq!(
            inflate_zlib(&z_bytes, DEFAULT_MAX_INFLATE_BYTES).unwrap(),
            payload
        );

        let mut gz_enc = GzEncoder::new(Vec::new(), Compression::default());
        gz_enc.write_all(&payload).unwrap();
        let gz_bytes = gz_enc.finish().unwrap();
        assert_eq!(
            inflate_gzip(&gz_bytes, DEFAULT_MAX_INFLATE_BYTES).unwrap(),
            payload
        );
    }

    #[test]
    fn enforces_max_output_bytes() {
        let payload = vec![b'A'; 4096];
        let mut gz_enc = GzEncoder::new(Vec::new(), Compression::best());
        gz_enc.write_all(&payload).unwrap();
        let gz_bytes = gz_enc.finish().unwrap();
        assert!(inflate_gzip(&gz_bytes, 1024).is_err());
        assert_eq!(inflate_gzip(&gz_bytes, 4096).unwrap().len(), 4096);
    }

    #[test]
    fn rejects_corrupt_streams() {
        assert!(inflate_zlib(b"short", 1024).is_err());
        assert!(inflate_gzip(b"short", 1024).is_err());
        assert!(inflate_gzip(&[0u8; 24], 1024).is_err());
    }
}
