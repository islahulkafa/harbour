#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "peer/peer_codec.hpp"
#include "peer/peer_connection.hpp"
#include "storage/piece_mapper.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

class PiecePicker {
public:
    PiecePicker(TorrentMeta meta, std::vector<bool> initial_have,
                std::vector<FilePriority> priorities, bool sequential = false,
                bool first_last_piece_priority = false);

    void AddPeerBitfield(const std::vector<bool>& peer_pieces);
    void OnPeerHave(std::uint32_t piece);
    void OnPeerRemoved(const std::vector<bool>& peer_pieces);

    void SetFilePriorities(std::span<const FilePriority> priorities);
    void SetSequential(bool sequential) noexcept { sequential_ = sequential; }
    void SetFirstLastPiecePriority(bool enabled);
    [[nodiscard]] bool FirstLastPiecePriority() const noexcept {
        return first_last_piece_priority_;
    }

    [[nodiscard]] std::vector<BlockId>
    PickNextBlocks(std::uint64_t peer_id, const std::vector<bool>& peer_pieces,
                   std::size_t max_blocks, std::span<const std::uint32_t> allowed_pieces = {},
                   std::span<const std::uint32_t> suggested_pieces = {});
    [[nodiscard]] std::optional<std::uint32_t>
    PickWholePieceForWebSeed(std::uint64_t webseed_peer_id);

    [[nodiscard]] bool MarkBlockReceived(std::uint32_t piece, std::uint32_t offset);
    void MarkPieceVerified(std::uint32_t piece);
    void MarkPieceFailed(std::uint32_t piece);
    void MarkBlocksFailed(std::uint32_t piece, std::span<const std::uint32_t> offsets);
    void CancelPeerRequests(std::uint64_t peer_id);
    void CancelPieceRequests(std::uint32_t piece, std::uint64_t peer_id);
    void CancelBlockRequest(const BlockId& block, std::uint64_t peer_id);

    [[nodiscard]] std::vector<std::pair<std::uint64_t, BlockId>>
    TakeEndgameCancellations(std::uint32_t piece, std::uint32_t offset,
                             std::uint64_t winning_peer_id);

    [[nodiscard]] bool IsComplete() const noexcept;
    [[nodiscard]] bool IsEndgame() const noexcept;
    [[nodiscard]] std::uint32_t HaveWantedCount() const noexcept { return have_wanted_count_; }
    [[nodiscard]] std::uint32_t WantedCount() const noexcept { return wanted_count_; }
    [[nodiscard]] const std::vector<std::uint32_t>& Availability() const noexcept {
        return availability_;
    }
    [[nodiscard]] const std::vector<bool>& HavePieces() const noexcept { return have_; }

private:
    enum class BlockState : std::uint8_t { Free, Requested, Received };

    struct BlockSlot {
        BlockId id;
        BlockState state{BlockState::Free};
        std::vector<std::uint64_t> requested_by;
    };

    struct PieceState {
        bool wanted{true};
        bool edge_priority{false};
        bool verifying{false};
        std::vector<BlockSlot> blocks;
        std::size_t received_count{0};
    };

    void RecomputeWantedCounts() noexcept;
    void RecomputeEdgePriorities() noexcept;

    PieceMapper mapper_;
    std::vector<bool> have_;
    std::vector<std::uint32_t> availability_;
    std::vector<PieceState> pieces_;
    std::vector<FilePriority> last_priorities_;
    bool sequential_{false};
    bool first_last_piece_priority_{false};
    std::uint32_t wanted_count_{0};
    std::uint32_t have_wanted_count_{0};
};

} // namespace harbour
