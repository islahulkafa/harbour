#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "crypto/bigint.hpp"
#include "crypto/error.hpp"
#include "crypto/rc4.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

enum class MseState {
    NeedMoreData,
    Established,
    Failed
};

class MseInitiator {
public:
    MseInitiator(InfoHash skey, std::span<const std::byte> initial_payload = {});

    [[nodiscard]] std::vector<std::byte> Start();
    [[nodiscard]] Result<MseState> Advance(
        std::vector<std::byte>& rx_buf,
        std::vector<std::byte>& tx_buf
    );

    [[nodiscard]] bool UseRc4() const noexcept { return use_rc4_; }
    // Returns {tx_cipher, rx_cipher}
    [[nodiscard]] std::pair<Rc4Cipher, Rc4Cipher> TakeCiphers();

private:
    enum class Step {
        WaitYb,
        WaitCryptoSelect,
        Done
    };

    InfoHash skey_;
    std::vector<std::byte> initial_payload_;
    BigUint priv_key_;
    std::vector<std::byte> shared_secret_;
    std::vector<std::byte> sync_hash_; // HASH('req1' || S) wait -> initiator searches VC!
    std::optional<Rc4Cipher> tx_cipher_;
    std::optional<Rc4Cipher> rx_cipher_;
    bool use_rc4_{true};
    Step step_{Step::WaitYb};
};

class MseResponder {
public:
    explicit MseResponder(std::vector<InfoHash> candidate_hashes);

    [[nodiscard]] Result<MseState> Advance(
        std::vector<std::byte>& rx_buf,
        std::vector<std::byte>& tx_buf
    );

    [[nodiscard]] const InfoHash& MatchedHash() const noexcept { return matched_hash_; }
    [[nodiscard]] std::span<const std::byte> InitialPayload() const noexcept {
        return initial_payload_;
    }
    [[nodiscard]] bool UseRc4() const noexcept { return use_rc4_; }
    // Returns {tx_cipher, rx_cipher}
    [[nodiscard]] std::pair<Rc4Cipher, Rc4Cipher> TakeCiphers();

private:
    enum class Step {
        WaitYa,
        WaitSyncReq1,
        WaitPadCAndIa,
        Done
    };

    std::vector<InfoHash> candidate_hashes_;
    BigUint priv_key_;
    std::vector<std::byte> shared_secret_;
    std::array<std::byte, 20> req1_hash_{};
    InfoHash matched_hash_{};
    std::optional<Rc4Cipher> tx_cipher_;
    std::optional<Rc4Cipher> rx_cipher_;
    std::uint16_t pad_c_len_{0};
    std::uint16_t ia_len_{0};
    bool reading_ia_{false};
    std::vector<std::byte> initial_payload_;
    bool use_rc4_{true};
    Step step_{Step::WaitYa};
};

} // namespace harbour
