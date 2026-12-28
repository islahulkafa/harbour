use std::sync::OnceLock;

use crate::crypto::sha256::{Sha256Hash, Sha256State, sha256_digest};

pub const MERKLE_BLOCK_SIZE: usize = 16384;

pub fn zero_hash(height: u32) -> &'static Sha256Hash {
    static ZEROS: OnceLock<[Sha256Hash; 64]> = OnceLock::new();
    let table = ZEROS.get_or_init(|| {
        let mut out = [[0u8; 32]; 64];
        for h in 1..out.len() {
            out[h] = hash_pair(&out[h - 1], &out[h - 1]);
        }
        out
    });
    &table[(height as usize).min(table.len() - 1)]
}

pub fn hash_pair(left: &Sha256Hash, right: &Sha256Hash) -> Sha256Hash {
    let mut sha = Sha256State::new();
    sha.update(left);
    sha.update(right);
    sha.finalize()
}

pub fn piece_layer_height(piece_length: u32) -> u32 {
    let blocks = (piece_length / MERKLE_BLOCK_SIZE as u32).max(1);
    blocks.trailing_zeros()
}

pub fn next_pow2_u32(v: u32) -> u32 {
    if v <= 1 { 1 } else { v.next_power_of_two() }
}

pub fn compute_block_hashes(piece_data: &[u8]) -> Vec<Sha256Hash> {
    if piece_data.is_empty() {
        return Vec::new();
    }
    piece_data
        .chunks(MERKLE_BLOCK_SIZE)
        .map(sha256_digest)
        .collect()
}

pub fn compute_piece_root_from_blocks(
    block_hashes: &[Sha256Hash],
    piece_length: u32,
    pad_to_piece_length: bool,
) -> Sha256Hash {
    if block_hashes.is_empty() {
        return *zero_hash(if pad_to_piece_length {
            piece_layer_height(piece_length)
        } else {
            0
        });
    }
    let min_blocks = if pad_to_piece_length {
        (piece_length / MERKLE_BLOCK_SIZE as u32).max(1)
    } else {
        1
    };
    let target = min_blocks.max(next_pow2_u32(block_hashes.len() as u32)) as usize;

    let mut level = block_hashes.to_vec();
    level.resize(target, *zero_hash(0));
    while level.len() > 1 {
        let mut next = Vec::with_capacity(level.len() / 2);
        for pair in level.as_chunks::<2>().0 {
            next.push(hash_pair(&pair[0], &pair[1]));
        }
        level = next;
    }
    level[0]
}

pub fn compute_piece_root(
    piece_data: &[u8],
    piece_length: u32,
    pad_to_piece_length: bool,
) -> Sha256Hash {
    let blocks = compute_block_hashes(piece_data);
    compute_piece_root_from_blocks(&blocks, piece_length, pad_to_piece_length)
}

pub fn compute_file_root_from_piece_layer(
    piece_hashes: &[Sha256Hash],
    piece_length: u32,
) -> Sha256Hash {
    if piece_hashes.is_empty() {
        return *zero_hash(0);
    }
    let base_h = piece_layer_height(piece_length);
    let target = next_pow2_u32(piece_hashes.len() as u32) as usize;
    let mut level = piece_hashes.to_vec();
    level.resize(target, *zero_hash(base_h));
    while level.len() > 1 {
        let mut next = Vec::with_capacity(level.len() / 2);
        for pair in level.as_chunks::<2>().0 {
            next.push(hash_pair(&pair[0], &pair[1]));
        }
        level = next;
    }
    level[0]
}

pub fn build_uncle_proof(
    base_nodes: &[Sha256Hash],
    base_height: u32,
    index: u32,
    length: u32,
    proof_layers: u32,
) -> Vec<Sha256Hash> {
    let mut uncles = Vec::new();
    if proof_layers == 0 || base_nodes.is_empty() || length == 0 {
        return uncles;
    }

    let pow2_n = next_pow2_u32(base_nodes.len() as u32) as usize;
    let mut level = base_nodes.to_vec();
    level.resize(pow2_n, *zero_hash(base_height));

    let span = next_pow2_u32(length);
    let skip_levels = span.trailing_zeros();
    let mut cur_h = base_height;
    let mut cur_idx = index;

    for _ in 0..skip_levels {
        if level.len() <= 1 {
            break;
        }
        let mut next = Vec::with_capacity(level.len() / 2);
        for pair in level.as_chunks::<2>().0 {
            next.push(hash_pair(&pair[0], &pair[1]));
        }
        level = next;
        cur_h += 1;
        cur_idx >>= 1;
    }

    for _ in 0..proof_layers {
        if level.len() <= 1 {
            break;
        }
        let sibling = (cur_idx ^ 1) as usize;
        if sibling < level.len() {
            uncles.push(level[sibling]);
        } else {
            uncles.push(*zero_hash(cur_h));
        }

        let mut next = Vec::with_capacity(level.len() / 2);
        for pair in level.as_chunks::<2>().0 {
            next.push(hash_pair(&pair[0], &pair[1]));
        }
        level = next;
        cur_h += 1;
        cur_idx >>= 1;
    }
    uncles
}

pub fn verify_merkle_proof(
    expected_root: &Sha256Hash,
    base_height: u32,
    index: u32,
    hashes: &[Sha256Hash],
    uncles: &[Sha256Hash],
) -> bool {
    if hashes.is_empty() {
        return false;
    }
    let span = next_pow2_u32(hashes.len() as u32);
    if (index & (span - 1)) != 0 {
        return false;
    }

    let mut level = hashes.to_vec();
    level.resize(span as usize, *zero_hash(base_height));
    while level.len() > 1 {
        let mut next = Vec::with_capacity(level.len() / 2);
        for pair in level.as_chunks::<2>().0 {
            next.push(hash_pair(&pair[0], &pair[1]));
        }
        level = next;
    }

    let mut cur = level[0];
    let mut cur_idx = index >> span.trailing_zeros();
    for uncle in uncles {
        if (cur_idx & 1) == 0 {
            cur = hash_pair(&cur, uncle);
        } else {
            cur = hash_pair(uncle, &cur);
        }
        cur_idx >>= 1;
    }
    cur == *expected_root
}

#[cfg(test)]
mod tests {
    use super::*;

    fn make_bytes(len: usize, seed: u8) -> Vec<u8> {
        (0..len)
            .map(|i| (i.wrapping_mul(37).wrapping_add(seed as usize)) as u8)
            .collect()
    }

    #[test]
    fn zero_hash_tower_and_proof_verification() {
        assert_eq!(*zero_hash(0), [0u8; 32]);
        assert_eq!(*zero_hash(1), hash_pair(zero_hash(0), zero_hash(0)));

        let small = make_bytes(12000, 5);
        assert_eq!(
            compute_piece_root(&small, 16384, false),
            sha256_digest(&small)
        );

        let pieces: Vec<Sha256Hash> = (0..4u8)
            .map(|i| compute_piece_root(&make_bytes(32768, i + 1), 32768, true))
            .collect();
        let file_root = compute_file_root_from_piece_layer(&pieces, 32768);
        let pl_h = piece_layer_height(32768);
        let uncles = build_uncle_proof(&pieces, pl_h, 0, 2, 1);
        assert_eq!(uncles.len(), 1);
        assert!(verify_merkle_proof(
            &file_root,
            pl_h,
            0,
            &pieces[..2],
            &uncles
        ));

        let mut tampered = pieces.clone();
        tampered[0][0] ^= 0x01;
        assert!(!verify_merkle_proof(
            &file_root,
            pl_h,
            0,
            &tampered[..2],
            &uncles
        ));
    }
}
