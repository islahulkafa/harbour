#include "swarm/super_seeder.hpp"

#include <algorithm>
#include <limits>

namespace harbour {

SuperSeeder::SuperSeeder(std::uint32_t piece_count)
    : piece_count_(piece_count), availability_(piece_count, 0U) {}

void SuperSeeder::OnPeerConnected(std::uint64_t peer_id) { allowed_pieces_.try_emplace(peer_id); }

void SuperSeeder::OnPeerDisconnected(std::uint64_t peer_id) {
    pending_offers_.erase(peer_id);
    allowed_pieces_.erase(peer_id);
}

void SuperSeeder::OnPeerBitfield(std::uint64_t peer_id, const std::vector<bool>& pieces) {
    const std::size_t n = std::min<std::size_t>(pieces.size(), piece_count_);
    for (std::size_t i = 0; i < n; ++i) {
        if (pieces[i]) {
            ++availability_[i];
            for (auto& [other_id, offer] : pending_offers_) {
                if (other_id != peer_id && offer.piece == static_cast<std::uint32_t>(i)) {
                    offer.redistributed = true;
                }
            }
        }
    }
}

void SuperSeeder::OnPeerHave(std::uint64_t peer_id, std::uint32_t piece) {
    if (piece >= piece_count_) {
        return;
    }
    ++availability_[piece];
    for (auto& [other_id, offer] : pending_offers_) {
        if (other_id != peer_id && offer.piece == piece) {
            offer.redistributed = true;
        }
    }
}

std::optional<std::uint32_t>
SuperSeeder::PickOfferForPeer(std::uint64_t peer_id, const std::vector<bool>& peer_pieces,
                              std::chrono::steady_clock::time_point now,
                              std::chrono::seconds stall_timeout) {
    if (piece_count_ == 0U) {
        return std::nullopt;
    }
    if (auto it = pending_offers_.find(peer_id); it != pending_offers_.end()) {
        const bool timed_out = (now - it->second.offered_at) >= stall_timeout;
        if (!it->second.redistributed && !timed_out) {
            return std::nullopt;
        }
        pending_offers_.erase(it);
    }

    const auto allowed_it = allowed_pieces_.find(peer_id);
    std::optional<std::uint32_t> best_piece;
    std::uint32_t best_avail = std::numeric_limits<std::uint32_t>::max();

    for (std::uint32_t p = 0; p < piece_count_; ++p) {
        if (p < peer_pieces.size() && peer_pieces[p]) {
            continue;
        }
        if (allowed_it != allowed_pieces_.end() && allowed_it->second.contains(p)) {
            // Skip pieces already offered to this peer unless fallback is needed.
            continue;
        }
        bool offered_elsewhere = false;
        for (const auto& [other_id, offer] : pending_offers_) {
            if (other_id != peer_id && offer.piece == p) {
                offered_elsewhere = true;
                break;
            }
        }
        if (offered_elsewhere) {
            continue;
        }
        if (availability_[p] < best_avail) {
            best_avail = availability_[p];
            best_piece = p;
            if (best_avail == 0U) {
                break;
            }
        }
    }

    if (!best_piece.has_value()) {
        for (std::uint32_t p = 0; p < piece_count_; ++p) {
            if (p < peer_pieces.size() && peer_pieces[p]) {
                continue;
            }
            if (allowed_it != allowed_pieces_.end() && allowed_it->second.contains(p)) {
                continue;
            }
            if (availability_[p] < best_avail) {
                best_avail = availability_[p];
                best_piece = p;
            }
        }
    }

    if (!best_piece.has_value()) {
        return std::nullopt;
    }

    pending_offers_[peer_id] =
        PendingOffer{.piece = *best_piece, .offered_at = now, .redistributed = false};
    allowed_pieces_[peer_id].insert(*best_piece);
    return best_piece;
}

bool SuperSeeder::IsPieceAllowedForPeer(std::uint64_t peer_id, std::uint32_t piece) const noexcept {
    const auto it = allowed_pieces_.find(peer_id);
    if (it == allowed_pieces_.end()) {
        return false;
    }
    return it->second.contains(piece);
}

std::size_t SuperSeeder::ActiveOfferCount() const noexcept { return pending_offers_.size(); }

} // namespace harbour
