#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "peer/extension_protocol.hpp"
#include "peer/peer_connection.hpp"
#include "platform/endpoint.hpp"
#include "platform/poller.hpp"
#include "session/settings.hpp"
#include "session/snapshot.hpp"
#include "storage/disk_manager.hpp"
#include "swarm/choker.hpp"
#include "swarm/piece_picker.hpp"
#include "swarm/rate_limiter.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/tracker_manager.hpp"

namespace harbour {

class TorrentSession {
public:
    TorrentSession(
        TorrentId id,
        InfoHash info_hash,
        std::string display_name,
        std::filesystem::path save_path,
        std::vector<std::vector<std::string>> tracker_tiers,
        std::array<std::byte, 20> local_peer_id,
        const SessionSettings& settings,
        DiskManager& disk,
        TrackerManager& trackers,
        Poller& poller
    );

    void InitializeWithMeta(
        TorrentMeta meta,
        std::vector<FilePriority> priorities,
        std::optional<ResumeData> resume = std::nullopt
    );

    void Pause();
    void Resume();
    void SetFilePriorities(std::vector<FilePriority> priorities);
    void SetSequential(bool sequential);
    void ForceRecheck();
    void ForceReannounce(std::uint16_t listen_port);
    void MoveStorage(std::filesystem::path new_save_path);
    void DeletePayloadFiles() const;

    void AddCandidatePeers(std::span<const Endpoint> peers);
    void AttachInboundPeer(std::unique_ptr<PeerConnection> peer);

    void OnSocketReady(NativeSocketHandle handle, PollEvents events, std::uint16_t listen_port);
    void OnDiskCompletion(const DiskCompletion& comp);
    void OnTrackerResult(const TrackerAnnounceResult& res);
    void OnTick(
        std::chrono::steady_clock::time_point now,
        std::uint16_t listen_port,
        RateLimiter& global_dl_limiter,
        RateLimiter& global_ul_limiter
    );

    [[nodiscard]] bool OwnsSocket(NativeSocketHandle handle) const noexcept;
    [[nodiscard]] TorrentId Id() const noexcept { return id_; }
    [[nodiscard]] const InfoHash& Hash() const noexcept { return info_hash_; }
    [[nodiscard]] TorrentState State() const noexcept { return state_; }
    [[nodiscard]] bool IsPrivate() const noexcept {
        return meta_.has_value() && meta_->is_private;
    }
    [[nodiscard]] const std::optional<TorrentMeta>& Meta() const noexcept { return meta_; }
    [[nodiscard]] std::size_t PeerCount() const noexcept { return peers_.size(); }
    [[nodiscard]] std::vector<Endpoint> ConnectedPeerEndpoints() const;
    [[nodiscard]] ResumeData BuildResumeData() const;
    [[nodiscard]] TorrentSnapshot BuildSnapshot() const;

    void ShutdownAllPeers();

private:
    void StartOutgoingConnections();
    void ProcessPeerRx(PeerConnection& peer);
    void HandleWireMessage(PeerConnection& peer, WireMessage& msg);
    void SendHandshake(PeerConnection& peer, std::uint16_t listen_port);
    void SendExtendedHandshake(PeerConnection& peer, std::uint16_t listen_port);
    void SendBitfield(PeerConnection& peer);
    void FillPipeline(PeerConnection& peer);
    void UpdateInterest(PeerConnection& peer);
    void BroadcastHave(std::uint32_t piece);
    void FlushAndUpdatePeer(PeerConnection& peer);
    void RemovePeer(std::uint64_t peer_id);
    void RequestTrackerAnnounce(TrackerEvent event, std::uint16_t listen_port);
    [[nodiscard]] std::uint64_t ComputeLeftBytes() const noexcept;

    TorrentId id_;
    InfoHash info_hash_;
    std::string display_name_;
    std::filesystem::path save_path_;
    std::vector<std::vector<std::string>> tracker_tiers_;
    std::array<std::byte, 20> local_peer_id_;
    const SessionSettings* settings_;
    DiskManager* disk_;
    TrackerManager* trackers_;
    Poller* poller_;

    TorrentState state_{TorrentState::FetchingMetadata};
    std::string error_message_;
    std::optional<TorrentMeta> meta_;
    std::vector<FilePriority> file_priorities_;
    std::unique_ptr<PiecePicker> picker_;
    std::unique_ptr<MetadataFetcher> metadata_fetcher_;
    PexState pex_state_;
    Choker choker_;
    RateLimiter dl_limiter_;
    RateLimiter ul_limiter_;
    bool sequential_{false};
    bool resume_after_check_{true};
    bool resume_after_move_{true};

    std::unordered_map<std::uint64_t, std::unique_ptr<PeerConnection>> peers_;
    std::unordered_map<NativeSocketHandle, std::uint64_t> handle_to_peer_;
    std::deque<Endpoint> candidate_peers_;
    std::set<Endpoint> known_candidates_;
    std::uint64_t next_peer_id_{1};

    std::uint64_t uploaded_bytes_{0};
    std::uint64_t downloaded_bytes_{0};
    double total_dl_bps_{0.0};
    double total_ul_bps_{0.0};

    std::vector<TrackerSnapshot> tracker_statuses_;
    bool announced_started_{false};
    bool announced_completed_{false};
    std::chrono::steady_clock::time_point next_announce_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point next_choke_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point next_pex_{std::chrono::steady_clock::now() + std::chrono::seconds(60)};
    std::chrono::steady_clock::time_point last_tick_{std::chrono::steady_clock::now()};
    std::uint32_t announce_interval_sec_{60};
};

} // namespace harbour
