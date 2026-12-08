#include "peer/mse_handshake.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>

#include "crypto/random.hpp"
#include "crypto/sha1.hpp"

namespace harbour {

namespace {

const BigUint& MsePrime() {
    static const BigUint prime = [] {
        const std::array<std::byte, 96> p_bytes{
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF},
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF},
            std::byte{0xC9}, std::byte{0x0F}, std::byte{0xDA}, std::byte{0xA2},
            std::byte{0x21}, std::byte{0x68}, std::byte{0xC2}, std::byte{0x34},
            std::byte{0xC4}, std::byte{0xC6}, std::byte{0x62}, std::byte{0x8B},
            std::byte{0x80}, std::byte{0xDC}, std::byte{0x1C}, std::byte{0xD1},
            std::byte{0x29}, std::byte{0x02}, std::byte{0x4E}, std::byte{0x08},
            std::byte{0x8A}, std::byte{0x67}, std::byte{0xCC}, std::byte{0x74},
            std::byte{0x02}, std::byte{0x0B}, std::byte{0xBE}, std::byte{0xA6},
            std::byte{0x3B}, std::byte{0x13}, std::byte{0x9B}, std::byte{0x22},
            std::byte{0x51}, std::byte{0x4A}, std::byte{0x08}, std::byte{0x79},
            std::byte{0x8E}, std::byte{0x34}, std::byte{0x04}, std::byte{0xDD},
            std::byte{0xEF}, std::byte{0x95}, std::byte{0x19}, std::byte{0xB3},
            std::byte{0xCD}, std::byte{0x3A}, std::byte{0x43}, std::byte{0x1B},
            std::byte{0x30}, std::byte{0x2B}, std::byte{0x0A}, std::byte{0x6D},
            std::byte{0xF2}, std::byte{0x5F}, std::byte{0x14}, std::byte{0x37},
            std::byte{0x4F}, std::byte{0xE1}, std::byte{0x35}, std::byte{0x6D},
            std::byte{0x6D}, std::byte{0x51}, std::byte{0xC2}, std::byte{0x45},
            std::byte{0xE4}, std::byte{0x85}, std::byte{0xB5}, std::byte{0x76},
            std::byte{0x62}, std::byte{0x5E}, std::byte{0x7E}, std::byte{0xC6},
            std::byte{0xF4}, std::byte{0x4C}, std::byte{0x42}, std::byte{0xE9},
            std::byte{0xA6}, std::byte{0x3A}, std::byte{0x36}, std::byte{0x20},
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF},
            std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}, std::byte{0xFF}
        };
        return BigUint::FromBigEndianBytes(p_bytes);
    }();
    return prime;
}

BigUint RandomPrivExponent() {
    std::array<std::byte, 20> buf{};
    (void)FillRandomBytes(buf);
    buf[0] |= std::byte{0x01};
    return BigUint::FromBigEndianBytes(buf);
}

std::vector<std::byte> RandomPadding(std::size_t max_len) {
    std::array<std::byte, 2> len_b{};
    (void)FillRandomBytes(len_b);
    const std::size_t n =
        ((static_cast<std::size_t>(std::to_integer<std::uint8_t>(len_b[0])) << 8U) |
         static_cast<std::size_t>(std::to_integer<std::uint8_t>(len_b[1]))) %
        (max_len + 1U);
    std::vector<std::byte> pad(n);
    (void)FillRandomBytes(pad);
    return pad;
}

Sha1Hash HashPrefix(std::string_view tag, std::span<const std::byte> data) {
    Sha1 sha;
    sha.Update(tag);
    sha.Update(data);
    return sha.Finalize();
}

Sha1Hash DeriveRc4Key(
    std::string_view tag,
    std::span<const std::byte> s,
    const InfoHash& skey
) {
    Sha1 sha;
    sha.Update(tag);
    sha.Update(s);
    sha.Update(skey);
    return sha.Finalize();
}

void WriteBe16(std::byte* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[1] = static_cast<std::byte>(v & 0xFFU);
}

void WriteBe32(std::byte* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    p[1] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    p[2] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    p[3] = static_cast<std::byte>(v & 0xFFU);
}

std::uint16_t ReadBe16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[0])) << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[1]))
    );
}

std::uint32_t ReadBe32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

} // namespace

MseInitiator::MseInitiator(InfoHash skey, std::span<const std::byte> initial_payload)
    : skey_(skey),
      initial_payload_(initial_payload.begin(), initial_payload.end()),
      priv_key_(RandomPrivExponent()) {}

std::vector<std::byte> MseInitiator::Start() {
    const auto ya = BigUint::ModPow(BigUint::FromUint64(2), priv_key_, MsePrime())
                        .ToBigEndianBytes(96);
    const auto pad = RandomPadding(64U);
    std::vector<std::byte> out;
    out.reserve(ya.size() + pad.size());
    out.insert(out.end(), ya.begin(), ya.end());
    out.insert(out.end(), pad.begin(), pad.end());
    return out;
}

Result<MseState> MseInitiator::Advance(
    std::vector<std::byte>& rx_buf,
    std::vector<std::byte>& tx_buf
) {
    if (step_ == Step::Done) {
        return MseState::Established;
    }

    if (step_ == Step::WaitYb) {
        if (rx_buf.size() < 96U) {
            return MseState::NeedMoreData;
        }
        const auto yb = BigUint::FromBigEndianBytes(std::span<const std::byte>(rx_buf.data(), 96U));
        rx_buf.erase(rx_buf.begin(), rx_buf.begin() + 96);

        shared_secret_ = BigUint::ModPow(yb, priv_key_, MsePrime()).ToBigEndianBytes(96);
        const auto ka = DeriveRc4Key("keyA", shared_secret_, skey_);
        const auto kb = DeriveRc4Key("keyB", shared_secret_, skey_);
        tx_cipher_.emplace(ka);
        rx_cipher_.emplace(kb);
        tx_cipher_->Discard(1024U);
        rx_cipher_->Discard(1024U);

        const auto req1 = HashPrefix("req1", shared_secret_);
        const auto req2 = HashPrefix("req2", skey_);
        const auto req3 = HashPrefix("req3", shared_secret_);
        std::array<std::byte, 20> xor_token{};
        for (std::size_t i = 0; i < 20U; ++i) {
            xor_token[i] = req2[i] ^ req3[i];
        }

        const auto pad_c = RandomPadding(16U);
        std::vector<std::byte> enc_part(14U + pad_c.size() + 2U + initial_payload_.size(), std::byte{0});
        // VC = 8 bytes 0
        // crypto_provide = 0x00000003 (plaintext | RC4)
        WriteBe32(enc_part.data() + 8, 0x00000003U);
        WriteBe16(enc_part.data() + 12, static_cast<std::uint16_t>(pad_c.size()));
        if (!pad_c.empty()) {
            std::memcpy(enc_part.data() + 14, pad_c.data(), pad_c.size());
        }
        WriteBe16(
            enc_part.data() + 14 + pad_c.size(),
            static_cast<std::uint16_t>(initial_payload_.size())
        );
        if (!initial_payload_.empty()) {
            std::memcpy(
                enc_part.data() + 16 + pad_c.size(),
                initial_payload_.data(),
                initial_payload_.size()
            );
        }
        tx_cipher_->ApplyInPlace(enc_part);

        tx_buf.insert(tx_buf.end(), req1.begin(), req1.end());
        tx_buf.insert(tx_buf.end(), xor_token.begin(), xor_token.end());
        tx_buf.insert(tx_buf.end(), enc_part.begin(), enc_part.end());

        step_ = Step::WaitCryptoSelect;
        return MseState::NeedMoreData;
    }

    if (step_ == Step::WaitCryptoSelect) {
        if (!rx_cipher_.has_value()) {
            return MakeError(ErrorCode::ProtocolError, "MSE rx cipher uninitialized");
        }
        // Locate encrypted VC (8 zero bytes under rx_cipher_)
        // Probe incrementally: rx_buf contains PadB (0..512 bytes) followed by ENCRYPT(VC || crypto_select || len(PadD) || PadD)
        if (rx_buf.size() < 14U) {
            return MseState::NeedMoreData;
        }
        const std::size_t max_scan = std::min<std::size_t>(rx_buf.size(), 512U + 14U);
        for (std::size_t pad_off = 0; pad_off + 14U <= max_scan; ++pad_off) {
            Rc4Cipher probe = rx_cipher_.value();
            std::array<std::byte, 14> hdr{};
            std::memcpy(hdr.data(), rx_buf.data() + pad_off, 14U);
            probe.ApplyInPlace(hdr);
            bool all_zero = true;
            for (std::size_t i = 0; i < 8U; ++i) {
                if (hdr[i] != std::byte{0}) {
                    all_zero = false;
                    break;
                }
            }
            if (!all_zero) {
                continue;
            }
            const std::uint32_t crypto_select = ReadBe32(hdr.data() + 8);
            const std::uint16_t pad_d_len = ReadBe16(hdr.data() + 12);
            if (pad_d_len > 512U) {
                continue;
            }
            if (rx_buf.size() < pad_off + 14U + pad_d_len) {
                return MseState::NeedMoreData;
            }
            std::vector<std::byte> pad_d(pad_d_len);
            if (pad_d_len > 0U) {
                std::memcpy(pad_d.data(), rx_buf.data() + pad_off + 14U, pad_d_len);
                probe.ApplyInPlace(pad_d);
            }
            *rx_cipher_ = probe;
            rx_buf.erase(
                rx_buf.begin(),
                rx_buf.begin() + static_cast<std::ptrdiff_t>(pad_off + 14U + pad_d_len)
            );
            use_rc4_ = (crypto_select & 0x02U) != 0U;
            step_ = Step::Done;
            return MseState::Established;
        }
        if (rx_buf.size() > 600U) {
            return MakeError(ErrorCode::ProtocolError, "MSE responder VC sync failed");
        }
        return MseState::NeedMoreData;
    }

    return MseState::Established;
}

std::pair<Rc4Cipher, Rc4Cipher> MseInitiator::TakeCiphers() {
    if (!tx_cipher_.has_value() || !rx_cipher_.has_value()) {
        return {Rc4Cipher(std::span<const std::byte>{}), Rc4Cipher(std::span<const std::byte>{})};
    }
    return {tx_cipher_.value(), rx_cipher_.value()};
}

MseResponder::MseResponder(std::vector<InfoHash> candidate_hashes)
    : candidate_hashes_(std::move(candidate_hashes)), priv_key_(RandomPrivExponent()) {}

Result<MseState> MseResponder::Advance(
    std::vector<std::byte>& rx_buf,
    std::vector<std::byte>& tx_buf
) {
    if (step_ == Step::Done) {
        return MseState::Established;
    }

    if (step_ == Step::WaitYa) {
        if (rx_buf.size() < 96U) {
            return MseState::NeedMoreData;
        }
        const auto ya = BigUint::FromBigEndianBytes(std::span<const std::byte>(rx_buf.data(), 96U));
        rx_buf.erase(rx_buf.begin(), rx_buf.begin() + 96);

        shared_secret_ = BigUint::ModPow(ya, priv_key_, MsePrime()).ToBigEndianBytes(96);
        req1_hash_ = HashPrefix("req1", shared_secret_);

        const auto yb = BigUint::ModPow(BigUint::FromUint64(2), priv_key_, MsePrime())
                            .ToBigEndianBytes(96);
        const auto pad_b = RandomPadding(64U);
        tx_buf.insert(tx_buf.end(), yb.begin(), yb.end());
        tx_buf.insert(tx_buf.end(), pad_b.begin(), pad_b.end());

        step_ = Step::WaitSyncReq1;
        return MseState::NeedMoreData;
    }

    if (step_ == Step::WaitSyncReq1) {
        if (rx_buf.size() < 20U) {
            return MseState::NeedMoreData;
        }
        const auto it = std::search(rx_buf.begin(), rx_buf.end(), req1_hash_.begin(), req1_hash_.end());
        if (it == rx_buf.end()) {
            if (rx_buf.size() > 600U) {
                return MakeError(ErrorCode::ProtocolError, "MSE initiator req1 sync failed");
            }
            return MseState::NeedMoreData;
        }
        const auto sync_pos = static_cast<std::size_t>(std::distance(rx_buf.begin(), it));
        if (rx_buf.size() < sync_pos + 20U + 20U + 14U) {
            return MseState::NeedMoreData;
        }

        const auto* xor_ptr = rx_buf.data() + sync_pos + 20U;
        const auto req3 = HashPrefix("req3", shared_secret_);
        bool matched = false;
        for (const auto& cand : candidate_hashes_) {
            const auto req2 = HashPrefix("req2", cand);
            bool ok = true;
            for (std::size_t i = 0; i < 20U; ++i) {
                if ((req2[i] ^ req3[i]) != xor_ptr[i]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                matched_hash_ = cand;
                matched = true;
                break;
            }
        }
        if (!matched) {
            return MakeError(ErrorCode::ProtocolError, "MSE unknown SKEY info_hash");
        }

        const auto ka = DeriveRc4Key("keyA", shared_secret_, matched_hash_);
        const auto kb = DeriveRc4Key("keyB", shared_secret_, matched_hash_);
        rx_cipher_.emplace(ka);
        tx_cipher_.emplace(kb);
        rx_cipher_->Discard(1024U);
        tx_cipher_->Discard(1024U);

        std::array<std::byte, 14> vc_and_meta{};
        std::memcpy(vc_and_meta.data(), rx_buf.data() + sync_pos + 40U, 14U);
        rx_cipher_->ApplyInPlace(vc_and_meta);

        for (std::size_t i = 0; i < 8U; ++i) {
            if (vc_and_meta[i] != std::byte{0}) {
                return MakeError(ErrorCode::ProtocolError, "MSE VC verification failed");
            }
        }
        const std::uint32_t crypto_provide = ReadBe32(vc_and_meta.data() + 8);
        pad_c_len_ = ReadBe16(vc_and_meta.data() + 12);
        if (pad_c_len_ > 512U || (crypto_provide & 0x03U) == 0U) {
            return MakeError(ErrorCode::ProtocolError, "Invalid MSE crypto_provide or PadC");
        }
        use_rc4_ = (crypto_provide & 0x02U) != 0U;

        rx_buf.erase(
            rx_buf.begin(),
            rx_buf.begin() + static_cast<std::ptrdiff_t>(sync_pos + 54U)
        );
        step_ = Step::WaitPadCAndIa;
        reading_ia_ = false;
    }

    if (step_ == Step::WaitPadCAndIa) {
        if (!rx_cipher_.has_value() || !tx_cipher_.has_value()) {
            return MakeError(ErrorCode::ProtocolError, "MSE ciphers uninitialized");
        }
        if (!reading_ia_) {
            if (rx_buf.size() < static_cast<std::size_t>(pad_c_len_) + 2U) {
                return MseState::NeedMoreData;
            }
            std::vector<std::byte> skip(pad_c_len_ + 2U);
            std::memcpy(skip.data(), rx_buf.data(), skip.size());
            rx_cipher_.value().ApplyInPlace(skip);
            ia_len_ = ReadBe16(skip.data() + pad_c_len_);
            rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(skip.size()));
            reading_ia_ = true;
        }
        if (rx_buf.size() < ia_len_) {
            return MseState::NeedMoreData;
        }
        if (ia_len_ > 0U) {
            initial_payload_.assign(
                rx_buf.begin(),
                rx_buf.begin() + static_cast<std::ptrdiff_t>(ia_len_)
            );
            rx_cipher_.value().ApplyInPlace(initial_payload_);
            rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(ia_len_));
        }

        const auto pad_d = RandomPadding(16U);
        std::vector<std::byte> reply(14U + pad_d.size(), std::byte{0});
        WriteBe32(reply.data() + 8, use_rc4_ ? 0x00000002U : 0x00000001U);
        WriteBe16(reply.data() + 12, static_cast<std::uint16_t>(pad_d.size()));
        if (!pad_d.empty()) {
            std::memcpy(reply.data() + 14, pad_d.data(), pad_d.size());
        }
        tx_cipher_.value().ApplyInPlace(reply);
        tx_buf.insert(tx_buf.end(), reply.begin(), reply.end());

        step_ = Step::Done;
        return MseState::Established;
    }

    return MseState::Established;
}

std::pair<Rc4Cipher, Rc4Cipher> MseResponder::TakeCiphers() {
    if (!tx_cipher_.has_value() || !rx_cipher_.has_value()) {
        return {Rc4Cipher(std::span<const std::byte>{}), Rc4Cipher(std::span<const std::byte>{})};
    }
    return {tx_cipher_.value(), rx_cipher_.value()};
}

} // namespace harbour
