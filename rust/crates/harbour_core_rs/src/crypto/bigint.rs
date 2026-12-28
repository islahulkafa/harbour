use num_bigint::BigUint;

use crate::error::{Error, Result};

pub fn multiply(lhs: &[u32], rhs: &[u32]) -> Vec<u32> {
    let a = BigUint::from_slice(lhs);
    let b = BigUint::from_slice(rhs);
    (a * b).to_u32_digits()
}

pub fn modulo(dividend: &[u32], divisor: &[u32]) -> Result<Vec<u32>> {
    let d = BigUint::from_slice(divisor);
    if d == BigUint::from(0u32) {
        return Err(Error::invalid_argument(
            "BigUint::Modulo divisor cannot be zero",
        ));
    }
    let n = BigUint::from_slice(dividend);
    Ok((n % d).to_u32_digits())
}

pub fn modpow(base: &[u32], exp: &[u32], modulus: &[u32]) -> Result<Vec<u32>> {
    let m = BigUint::from_slice(modulus);
    if m == BigUint::from(0u32) {
        return Err(Error::invalid_argument(
            "BigUint::ModPow modulus cannot be zero",
        ));
    }
    let b = BigUint::from_slice(base);
    let e = BigUint::from_slice(exp);
    Ok(b.modpow(&e, &m).to_u32_digits())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex_to_bytes(hex: &str) -> Vec<u8> {
        (0..hex.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
            .collect()
    }

    #[test]
    fn computes_small_and_768bit_mse_dh() {
        assert_eq!(modpow(&[4], &[13], &[497]).unwrap(), vec![445]);
        assert!(modulo(&[5], &[]).is_err());
        assert!(modpow(&[5], &[2], &[]).is_err());

        let p_bytes = hex_to_bytes(
            "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74\
             020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437\
             4FE1356D6D51C245E485B576625E7EC6F44C42E9A63A3620FFFFFFFFFFFFFFFF",
        );
        let p = BigUint::from_bytes_be(&p_bytes).to_u32_digits();
        let a = BigUint::from_bytes_be(&hex_to_bytes("0123456789abcdef0123456789abcdef01234567"))
            .to_u32_digits();
        let ya_limbs = modpow(&[2], &a, &p).unwrap();
        let mut ya = BigUint::from_slice(&ya_limbs).to_bytes_be();
        if ya.len() < 96 {
            let mut padded = vec![0u8; 96 - ya.len()];
            padded.extend_from_slice(&ya);
            ya = padded;
        }
        assert_eq!(
            ya,
            hex_to_bytes(
                "0ac686f018c221e32d3267dabc909c7571d6daac3a982ff99474cd5f0a22dc56\
                 db7b038471dd21fda504be65097fc946114b8101a427a5235102bf2252bb3678\
                 67770711d3ac421c9a8fbd8f282f35e4b849828f205338607d6b5229fbd887e5"
            )
        );
    }
}
