#include "swarm/piece_picker.hpp"

#include <algorithm>
#include <numeric>
#include <random>

namespace harbour {

PiecePicker::PiecePicker(TorrentMeta meta, std::vector<bool> initial_have,
                         std::vector<FilePriority> priorities, bool sequential,
                         bool first_last_piece_priority)
    : mapper_(std::move(meta)), have_(std::move(initial_have)),
      availability_(mapper_.Meta().PieceCount(), 0U), pieces_(mapper_.Meta().PieceCount()),
      sequential_(sequential), first_last_piece_priority_(first_last_piece_priority) {
    const std::uint32_t count = mapper_.Meta().PieceCount();
    have_.resize(count, false);

    for (std::uint32_t p = 0; p < count; ++p) {
        const std::uint32_t p_size = mapper_.Meta().PieceSize(p);
        for (std::uint32_t off = 0; off < p_size; off += kBlockSize) {
            const std::uint32_t len = std::min(kBlockSize, p_size - off);
            pieces_[p].blocks.push_back(
                BlockSlot{.id = BlockId{p, off, len},
                          .state = have_[p] ? BlockState::Received : BlockState::Free,
                          .requested_by = {}});
        }
        if (have_[p]) {
            pieces_[p].received_count = pieces_[p].blocks.size();
        }
    }
    SetFilePriorities(priorities);
}

void PiecePicker::RecomputeWantedCounts() noexcept {
    wanted_count_ = 0;
    have_wanted_count_ = 0;
    for (std::size_t p = 0; p < pieces_.size(); ++p) {
        if (pieces_[p].wanted) {
            ++wanted_count_;
            if (have_[p]) {
                ++have_wanted_count_;
            }
        }
    }
}

void PiecePicker::RecomputeEdgePriorities() noexcept {
    for (auto& st : pieces_) {
        st.edge_priority = false;
    }
    const auto& meta = mapper_.Meta();
    if (!first_last_piece_priority_ || meta.piece_length == 0U || pieces_.empty()) {
        return;
    }
    for (std::size_t i = 0; i < meta.files.size(); ++i) {
        const auto& f = meta.files[i];
        if (f.is_pad || f.length == 0U) {
            continue;
        }
        if (i < last_priorities_.size() && last_priorities_[i] == FilePriority::Skip) {
            continue;
        }
        const auto first_p = static_cast<std::uint32_t>(f.offset / meta.piece_length);
        const auto last_p =
            static_cast<std::uint32_t>((f.offset + f.length - 1U) / meta.piece_length);
        if (first_p < pieces_.size()) {
            pieces_[first_p].edge_priority = true;
        }
        if (last_p < pieces_.size()) {
            pieces_[last_p].edge_priority = true;
        }
    }
}

void PiecePicker::SetFilePriorities(std::span<const FilePriority> priorities) {
    last_priorities_.assign(priorities.begin(), priorities.end());
    for (std::uint32_t p = 0; p < pieces_.size(); ++p) {
        pieces_[p].wanted = mapper_.IsPieceWanted(p, priorities);
    }
    RecomputeEdgePriorities();
    RecomputeWantedCounts();
}

void PiecePicker::SetFirstLastPiecePriority(bool enabled) {
    if (first_last_piece_priority_ == enabled) {
        return;
    }
    first_last_piece_priority_ = enabled;
    RecomputeEdgePriorities();
}

void PiecePicker::AddPeerBitfield(const std::vector<bool>& peer_pieces) {
    const std::size_t n = std::min(peer_pieces.size(), availability_.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (peer_pieces[i]) {
            ++availability_[i];
        }
    }
}

void PiecePicker::OnPeerHave(std::uint32_t piece) {
    if (piece < availability_.size()) {
        ++availability_[piece];
    }
}

void PiecePicker::OnPeerRemoved(const std::vector<bool>& peer_pieces) {
    const std::size_t n = std::min(peer_pieces.size(), availability_.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (peer_pieces[i] && availability_[i] > 0U) {
            --availability_[i];
        }
    }
}

bool PiecePicker::IsComplete() const noexcept { return have_wanted_count_ >= wanted_count_; }

bool PiecePicker::IsEndgame() const noexcept {
    if (IsComplete()) {
        return false;
    }
    for (std::size_t p = 0; p < pieces_.size(); ++p) {
        if (!pieces_[p].wanted || have_[p] || pieces_[p].verifying) {
            continue;
        }
        for (const auto& blk : pieces_[p].blocks) {
            if (blk.state == BlockState::Free) {
                return false;
            }
        }
    }
    return true;
}

std::vector<BlockId> PiecePicker::PickNextBlocks(std::uint64_t peer_id,
                                                 const std::vector<bool>& peer_pieces,
                                                 std::size_t max_blocks,
                                                 std::span<const std::uint32_t> allowed_pieces,
                                                 std::span<const std::uint32_t> suggested_pieces) {
    std::vector<BlockId> picked;
    if (max_blocks == 0U || IsComplete()) {
        return picked;
    }

    struct Candidate {
        std::uint8_t tier{2};
        std::uint32_t avail{0};
        std::uint32_t tie{0};
        std::uint32_t piece{0};
    };

    static thread_local std::uint64_t rng_state = []() {
        std::random_device rd;
        return (static_cast<std::uint64_t>(rd()) << 32U) | rd() | 1ULL;
    }();
    auto next_rand = []() noexcept -> std::uint32_t {
        std::uint64_t x = rng_state;
        x ^= x >> 12U;
        x ^= x << 25U;
        x ^= x >> 27U;
        rng_state = x;
        return static_cast<std::uint32_t>((x * 0x2545F4914F6CDD1DULL) >> 32U);
    };

    std::vector<Candidate> candidates;
    const std::size_t n_pieces = std::min(pieces_.size(), peer_pieces.size());
    candidates.reserve(
        allowed_pieces.empty() ? std::min<std::size_t>(n_pieces, 1024U) : allowed_pieces.size());

    auto eval_piece = [&](std::uint32_t p) {
        if (p >= n_pieces) {
            return;
        }
        const auto& st = pieces_[p];
        if (!st.wanted || have_[p] || st.verifying || !peer_pieces[p]) {
            return;
        }
        bool has_free = false;
        bool has_non_free = st.received_count > 0;
        for (const auto& slot : st.blocks) {
            if (slot.state == BlockState::Free) {
                has_free = true;
                if (has_non_free) {
                    break;
                }
            } else {
                has_non_free = true;
                if (has_free) {
                    break;
                }
            }
        }
        if (!has_free) {
            return;
        }
        const bool is_suggested =
            !suggested_pieces.empty() &&
            std::find(suggested_pieces.begin(), suggested_pieces.end(), p) !=
                suggested_pieces.end();
        std::uint8_t tier = 3;
        if (!sequential_) {
            if (has_non_free) {
                tier = 0;
            } else if (st.edge_priority) {
                tier = 1;
            } else if (is_suggested) {
                tier = 2;
            } else {
                tier = 3;
            }
        } else if (first_last_piece_priority_) {
            tier = st.edge_priority ? 1 : 3;
        }
        candidates.push_back(Candidate{
            .tier = tier,
            .avail = availability_[p],
            .tie = sequential_ ? p : next_rand(),
            .piece = p,
        });
    };

    if (allowed_pieces.empty()) {
        for (std::uint32_t p = 0; p < n_pieces; ++p) {
            eval_piece(p);
        }
    } else {
        for (std::uint32_t p : allowed_pieces) {
            eval_piece(p);
        }
    }

    if (!candidates.empty()) {
        auto cmp = [](const Candidate& a, const Candidate& b) noexcept {
            if (a.tier != b.tier) {
                return a.tier < b.tier;
            }
            if (a.avail != b.avail) {
                return a.avail < b.avail;
            }
            return a.tie < b.tie;
        };
        const std::size_t k = std::min(max_blocks, candidates.size());
        if (k < candidates.size()) {
            std::ranges::nth_element(
                candidates, candidates.begin() + static_cast<std::ptrdiff_t>(k), cmp);
            candidates.resize(k);
        }
        std::ranges::sort(candidates, cmp);

        for (const auto& c : candidates) {
            for (auto& slot : pieces_[c.piece].blocks) {
                if (picked.size() >= max_blocks) {
                    return picked;
                }
                if (slot.state == BlockState::Free) {
                    slot.state = BlockState::Requested;
                    slot.requested_by.push_back(peer_id);
                    picked.push_back(slot.id);
                }
            }
        }
    }

    if (picked.size() < max_blocks && IsEndgame()) {
        for (std::uint32_t p = 0; p < n_pieces; ++p) {
            auto& st = pieces_[p];
            if (!st.wanted || have_[p] || st.verifying || !peer_pieces[p]) {
                continue;
            }
            for (auto& slot : st.blocks) {
                if (picked.size() >= max_blocks) {
                    return picked;
                }
                if (slot.state == BlockState::Requested &&
                    std::ranges::find(slot.requested_by, peer_id) == slot.requested_by.end()) {
                    slot.requested_by.push_back(peer_id);
                    picked.push_back(slot.id);
                }
            }
        }
    }

    return picked;
}

std::optional<std::uint32_t> PiecePicker::PickWholePieceForWebSeed(std::uint64_t webseed_peer_id) {
    for (int pass = 0; pass < (first_last_piece_priority_ ? 2 : 1); ++pass) {
        const bool want_edge = first_last_piece_priority_ && (pass == 0);
        for (std::uint32_t p = 0; p < pieces_.size(); ++p) {
            auto& st = pieces_[p];
            if (have_[p] || !st.wanted || st.verifying || st.blocks.empty()) {
                continue;
            }
            if (want_edge && !st.edge_priority) {
                continue;
            }
            const bool all_free = std::ranges::all_of(
                st.blocks, [](const BlockSlot& s) { return s.state == BlockState::Free; });
            if (!all_free) {
                continue;
            }
            for (auto& slot : st.blocks) {
                slot.state = BlockState::Requested;
                slot.requested_by.push_back(webseed_peer_id);
            }
            return p;
        }
    }
    return std::nullopt;
}

bool PiecePicker::MarkBlockReceived(std::uint32_t piece, std::uint32_t offset) {
    if (piece >= pieces_.size()) {
        return false;
    }
    auto& st = pieces_[piece];
    for (auto& slot : st.blocks) {
        if (slot.id.offset == offset) {
            if (slot.state != BlockState::Received) {
                slot.state = BlockState::Received;
                ++st.received_count;
            }
            break;
        }
    }
    if (st.received_count == st.blocks.size() && !st.verifying && !have_[piece]) {
        st.verifying = true;
        return true;
    }
    return false;
}

void PiecePicker::MarkPieceVerified(std::uint32_t piece) {
    if (piece >= pieces_.size()) {
        return;
    }
    pieces_[piece].verifying = false;
    if (!have_[piece]) {
        have_[piece] = true;
        if (pieces_[piece].wanted) {
            ++have_wanted_count_;
        }
    }
}

void PiecePicker::MarkPieceFailed(std::uint32_t piece) {
    if (piece >= pieces_.size()) {
        return;
    }
    auto& st = pieces_[piece];
    st.verifying = false;
    st.received_count = 0;
    for (auto& slot : st.blocks) {
        slot.state = BlockState::Free;
        slot.requested_by.clear();
    }
}

void PiecePicker::MarkBlocksFailed(std::uint32_t piece, std::span<const std::uint32_t> offsets) {
    if (piece >= pieces_.size()) {
        return;
    }
    auto& st = pieces_[piece];
    st.verifying = false;
    for (std::uint32_t off : offsets) {
        for (auto& slot : st.blocks) {
            if (slot.id.offset == off) {
                if (slot.state == BlockState::Received && st.received_count > 0U) {
                    --st.received_count;
                }
                slot.state = BlockState::Free;
                slot.requested_by.clear();
                break;
            }
        }
    }
}

void PiecePicker::CancelPeerRequests(std::uint64_t peer_id) {
    for (auto& st : pieces_) {
        for (auto& slot : st.blocks) {
            if (slot.state == BlockState::Requested) {
                std::erase(slot.requested_by, peer_id);
                if (slot.requested_by.empty()) {
                    slot.state = BlockState::Free;
                }
            }
        }
    }
}

void PiecePicker::CancelPieceRequests(std::uint32_t piece, std::uint64_t peer_id) {
    if (piece >= pieces_.size()) {
        return;
    }
    for (auto& slot : pieces_[piece].blocks) {
        if (slot.state == BlockState::Requested) {
            std::erase(slot.requested_by, peer_id);
            if (slot.requested_by.empty()) {
                slot.state = BlockState::Free;
            }
        }
    }
}

void PiecePicker::CancelBlockRequest(const BlockId& block, std::uint64_t peer_id) {
    if (block.piece >= pieces_.size()) {
        return;
    }
    for (auto& slot : pieces_[block.piece].blocks) {
        if (slot.id.offset == block.offset && slot.state == BlockState::Requested) {
            std::erase(slot.requested_by, peer_id);
            if (slot.requested_by.empty()) {
                slot.state = BlockState::Free;
            }
            break;
        }
    }
}

std::vector<std::pair<std::uint64_t, BlockId>>
PiecePicker::TakeEndgameCancellations(std::uint32_t piece, std::uint32_t offset,
                                      std::uint64_t winning_peer_id) {
    std::vector<std::pair<std::uint64_t, BlockId>> cancels;
    if (piece >= pieces_.size()) {
        return cancels;
    }
    for (auto& slot : pieces_[piece].blocks) {
        if (slot.id.offset == offset) {
            for (std::uint64_t pid : slot.requested_by) {
                if (pid != winning_peer_id) {
                    cancels.emplace_back(pid, slot.id);
                }
            }
            slot.requested_by.clear();
            break;
        }
    }
    return cancels;
}

} // namespace harbour
