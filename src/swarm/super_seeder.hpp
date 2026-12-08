#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace harbour {

class SuperSeeder {
public:
    explicit SuperSeeder(std::uint32_t piece_count);

    void OnPeerConnected(std::uint64_t peer_id);
    void OnPeerDisconnected(std::uint64_t peer_id);
    void OnPeerBitfield(std::uint64_t peer_id, const std::vector<bool>& pieces);
    void OnPeerHave(std::uint64_t peer_id, std::uint32_t piece);

    [[nodiscard]] std::optional<std::uint32_t>
    PickOfferForPeer(std::uint64_t peer_id, const std::vector<bool>& peer_pieces,
                     std::chrono::steady_clock::time_point now,
                     std::chrono::seconds stall_timeout = std::chrono::seconds(60));
    [[nodiscard]] bool IsPieceAllowedForPeer(std::uint64_t peer_id,
                                             std::uint32_t piece) const noexcept;
    [[nodiscard]] std::size_t ActiveOfferCount() const noexcept;

private:
    struct PendingOffer {
        std::uint32_t piece{0};
        std::chrono::steady_clock::time_point offered_at{};
        bool redistributed{false};
    };

    std::uint32_t piece_count_{0};
    std::vector<std::uint32_t> availability_;
    std::unordered_map<std::uint64_t, PendingOffer> pending_offers_;
    std::unordered_map<std::uint64_t, std::unordered_set<std::uint32_t>> allowed_pieces_;
};

} // namespace harbour
