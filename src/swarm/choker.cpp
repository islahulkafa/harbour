#include "swarm/choker.hpp"

#include <algorithm>
#include <unordered_set>

namespace harbour {

ChokeDecisions Choker::Evaluate(std::span<const ChokerPeerSnapshot> peers, bool is_seeding,
                                std::size_t max_unchoked) {
    ChokeDecisions out;
    if (max_unchoked == 0U || peers.empty()) {
        return out;
    }

    std::vector<ChokerPeerSnapshot> eligible;
    eligible.reserve(peers.size());
    for (const auto& p : peers) {
        if (p.peer_interested && !p.snubbed) {
            eligible.push_back(p);
        }
    }

    std::ranges::sort(eligible, [&](const ChokerPeerSnapshot& a, const ChokerPeerSnapshot& b) {
        const double ra = is_seeding ? a.upload_bps : a.download_bps;
        const double rb = is_seeding ? b.upload_bps : b.download_bps;
        if (ra != rb) {
            return ra > rb;
        }
        return a.id < b.id;
    });

    const std::size_t regular_slots = max_unchoked > 1U ? (max_unchoked - 1U) : max_unchoked;
    std::unordered_set<std::uint64_t> target_unchoked;

    for (std::size_t i = 0; i < std::min(regular_slots, eligible.size()); ++i) {
        target_unchoked.insert(eligible[i].id);
        if (eligible[i].currently_choked) {
            out.to_unchoke.push_back(eligible[i].id);
        }
    }

    if (max_unchoked > 1U) {
        const bool rotate_optimistic =
            (round_ % 3U == 0U) ||
            std::ranges::none_of(eligible, [this](const ChokerPeerSnapshot& p) {
                return p.id == optimistic_peer_id_;
            });

        if (rotate_optimistic) {
            optimistic_peer_id_ = 0;
            for (const auto& p : eligible) {
                if (!target_unchoked.contains(p.id)) {
                    optimistic_peer_id_ = p.id;
                    break;
                }
            }
        }
        if (optimistic_peer_id_ != 0 && !target_unchoked.contains(optimistic_peer_id_)) {
            target_unchoked.insert(optimistic_peer_id_);
            for (const auto& p : eligible) {
                if (p.id == optimistic_peer_id_ && p.currently_choked) {
                    out.to_unchoke.push_back(optimistic_peer_id_);
                    break;
                }
            }
        }
    }

    for (const auto& p : peers) {
        if (!p.currently_choked && !target_unchoked.contains(p.id)) {
            out.to_choke.push_back(p.id);
        }
    }

    ++round_;
    return out;
}

} // namespace harbour
