#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace harbour {

struct ChokerPeerSnapshot {
    std::uint64_t id{0};
    bool peer_interested{false};
    bool currently_choked{true};
    bool snubbed{false};
    double download_bps{0.0};
    double upload_bps{0.0};
};

struct ChokeDecisions {
    std::vector<std::uint64_t> to_unchoke;
    std::vector<std::uint64_t> to_choke;
};

class Choker {
public:
    [[nodiscard]] ChokeDecisions Evaluate(std::span<const ChokerPeerSnapshot> peers,
                                          bool is_seeding, std::size_t max_unchoked = 4);

private:
    std::size_t round_{0};
    std::uint64_t optimistic_peer_id_{0};
};

} // namespace harbour
