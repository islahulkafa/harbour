#pragma once

#include <array>
#include <atomic>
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

#include "net/ip_filter.hpp"
#include "net/utp_manager.hpp"
#include "net/web_seed_manager.hpp"
#include "peer/extension_protocol.hpp"
#include "peer/peer_connection.hpp"
#include "platform/endpoint.hpp"
#include "platform/network_interface.hpp"
#include "platform/poller.hpp"
#include "session/session_log.hpp"
#include "session/settings.hpp"
#include "session/snapshot.hpp"
#include "storage/disk_manager.hpp"
#include "swarm/choker.hpp"
#include "swarm/piece_picker.hpp"
#include "swarm/rate_limiter.hpp"
#include "swarm/super_seeder.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/resume_data.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/tracker_manager.hpp"

namespace harbour {

class TorrentSession {
public:
    TorrentSession(TorrentId id, InfoHash info_hash, std::string display_name,
                   std::filesystem::path save_path,
                   std::vector<std::vector<std::string>> tracker_tiers,
                   std::array<std::byte, 20> local_peer_id, const SessionSettings& settings,
                   DiskManager& disk, TrackerManager& trackers, Poller& poller);

    void InitializeWithMeta(TorrentMeta meta, std::vector<FilePriority> priorities,
                            std::optional<ResumeData> resume = std::nullopt);

    void Pause();
    void Resume();
    void SetQueued(bool queued);
    void SetFilePriorities(std::vector<FilePriority> priorities);
    void SetSequential(bool sequential);
    void SetFirstLastPiecePriority(bool enabled);
    void SetSuperSeeding(bool enabled);
    void RenameDisplay(std::string new_name);
    void RenameFile(std::size_t file_index, std::filesystem::path new_relative_path);
    [[nodiscard]] Result<std::vector<std::byte>> ExportTorrentBytes() const;
    void ForceRecheck();
    void SetCompletionModeOverride(CompletionModeOverride mode) noexcept {
        completion_mode_override_ = mode;
    }
    [[nodiscard]] bool ConsumeSeedLimitRemoveRequested() noexcept;
    void ForceReannounce(std::uint16_t listen_port);
    void RequestTrackerScrape();
    void MaybeAutoScrape(std::chrono::steady_clock::time_point now);
    void MoveStorage(std::filesystem::path new_save_path);
    void DeletePayloadFiles() const;
    void SetCategory(std::string category) { category_ = std::move(category); }
    void SetAutoTmm(bool enabled) noexcept { auto_tmm_ = enabled; }
    [[nodiscard]] bool IsAutoTmm() const noexcept { return auto_tmm_; }
    void AddTag(const std::string& tag);
    void RemoveTag(const std::string& tag);
    void SetQueuePosition(std::uint32_t pos) noexcept { queue_position_ = pos; }
    [[nodiscard]] const std::filesystem::path& SavePath() const noexcept { return save_path_; }
    [[nodiscard]] const std::string& Category() const noexcept { return category_; }
    [[nodiscard]] const std::vector<std::string>& Tags() const noexcept { return tags_; }
    [[nodiscard]] std::uint32_t QueuePosition() const noexcept { return queue_position_; }
    [[nodiscard]] bool IsUserPaused() const noexcept { return user_paused_; }
    [[nodiscard]] bool IsSeedingStage() const noexcept { return picker_ && picker_->IsComplete(); }
    void SetUtpManager(UtpManager* utp_manager) noexcept { utp_manager_ = utp_manager; }
    void SetWebSeedManager(WebSeedManager* web_seed_manager) noexcept {
        web_seed_manager_ = web_seed_manager;
    }
    void SetRateLimits(std::uint64_t download_bps, std::uint64_t upload_bps) noexcept;
    void SetSeedingOverrides(double ratio, std::int32_t time_minutes) noexcept;
    void SetCompletionCallback(std::function<void(CompletionNotice)> cb) noexcept {
        on_completed_ = std::move(cb);
    }
    void SetLogCallback(std::function<void(LogLevel, LogCategory, std::string)> cb) noexcept {
        on_log_ = std::move(cb);
    }
    using TrafficCallback =
        std::function<void(std::uint64_t dl, std::uint64_t ul, std::uint64_t wasted,
                           std::uint64_t hashfail_bytes, std::uint64_t hashfail_count)>;
    void SetTrafficCallback(TrafficCallback cb) noexcept { on_traffic_ = std::move(cb); }
    using ExternalIpCallback =
        std::function<void(const IpAddress& reporter_ip, const IpAddress& observed_ip)>;
    void SetExternalIpCallback(ExternalIpCallback cb) noexcept { on_external_ip_ = std::move(cb); }
    bool RequestHolepunch(const Endpoint& relay_ep, const Endpoint& target_ep);
    void SetTrackers(std::vector<std::vector<std::string>> tiers);
    void SetWebSeeds(std::vector<std::string> urls);
    void AddManualPeer(const Endpoint& ep);
    void DisconnectPeersByIp(const IpAddress& ip);
    void OnWebSeedResult(const WebSeedPieceResult& res);
    void SetIpFilter(std::shared_ptr<const IpFilter> ip_filter,
                     std::atomic<std::uint64_t>* blocked_counter) noexcept {
        ip_filter_ = std::move(ip_filter);
        blocked_counter_ = blocked_counter;
    }
    void SetBindConfig(BindConfig bind_cfg) noexcept { bind_cfg_ = std::move(bind_cfg); }
    void SetLocalPeerId(const std::array<std::byte, 20>& peer_id) noexcept {
        local_peer_id_ = peer_id;
    }

    void AddCandidatePeers(std::span<const Endpoint> peers);
    void AttachInboundPeer(std::unique_ptr<PeerConnection> peer);

    void OnSocketReady(NativeSocketHandle handle, PollEvents events, std::uint16_t listen_port);
    void OnDiskCompletion(const DiskCompletion& comp);
    void OnTrackerResult(const TrackerAnnounceResult& res);
    void OnTrackerScrape(const TrackerScrapeResult& res);
    void OnDhtScrape(std::uint32_t seeders, std::uint32_t leechers) noexcept;
    void OnTick(std::chrono::steady_clock::time_point now, std::uint16_t listen_port,
                RateLimiter& global_dl_limiter, RateLimiter& global_ul_limiter,
                std::size_t* global_half_open_budget = nullptr);

    [[nodiscard]] bool OwnsSocket(NativeSocketHandle handle) const noexcept;
    [[nodiscard]] std::size_t HalfOpenCount() const noexcept;
    [[nodiscard]] TorrentId Id() const noexcept { return id_; }
    [[nodiscard]] const std::string& Name() const noexcept { return display_name_; }
    [[nodiscard]] const InfoHash& Hash() const noexcept { return info_hash_; }
    [[nodiscard]] std::optional<InfoHash> SecondarySwarmHash() const noexcept;
    [[nodiscard]] bool HasV2() const noexcept {
        return info_hash_v2_.has_value() || (meta_.has_value() && meta_->HasV2());
    }
    void SetSwarmHashes(std::optional<InfoHash> v1_hash,
                        std::optional<Sha256Hash> v2_hash) noexcept {
        info_hash_v1_ = v1_hash;
        info_hash_v2_ = v2_hash;
    }
    void SetMagnetSelectOnly(std::vector<MagnetFileRange> ranges) {
        magnet_select_only_ = std::move(ranges);
    }
    void SetMetadataPreviewOnly(bool enabled) noexcept { metadata_preview_only_ = enabled; }
    [[nodiscard]] const std::optional<TorrentMeta>& PreviewMeta() const noexcept {
        return preview_meta_;
    }
    [[nodiscard]] TorrentState State() const noexcept { return state_; }
    [[nodiscard]] bool IsPrivate() const noexcept { return meta_.has_value() && meta_->is_private; }
    [[nodiscard]] const std::optional<TorrentMeta>& Meta() const noexcept { return meta_; }
    [[nodiscard]] std::size_t PeerCount() const noexcept { return peers_.size(); }
    [[nodiscard]] std::vector<Endpoint> ConnectedPeerEndpoints() const;
    [[nodiscard]] ResumeData BuildResumeData() const;
    [[nodiscard]] TorrentSnapshot BuildSnapshot() const;

    void ShutdownAllPeers();

private:
    void EnterSeeding() noexcept;
    void HandleStorageFailure(const Error& err);
    void StartOutgoingConnections(std::size_t* global_half_open_budget = nullptr);
    void PumpVirtualTransports(std::chrono::steady_clock::time_point now,
                               std::uint16_t listen_port);
    void PumpWebSeeds(std::chrono::steady_clock::time_point now);
    [[nodiscard]] std::size_t AllowedDownloadBytes(std::size_t desired) noexcept;
    [[nodiscard]] std::size_t AllowedUploadBytes(std::size_t desired) noexcept;
    void InitiateOutboundHandshake(PeerConnection& peer, std::uint16_t listen_port);
    void ProcessPeerRx(PeerConnection& peer);
    void HandleWireMessage(PeerConnection& peer, WireMessage& msg);
    void SendHandshake(PeerConnection& peer, std::uint16_t listen_port);
    void SendExtendedHandshake(PeerConnection& peer, std::uint16_t listen_port);
    void SendBitfield(PeerConnection& peer);
    void FillPipeline(PeerConnection& peer);
    void UpdateInterest(PeerConnection& peer);
    void BroadcastHave(std::uint32_t piece);
    void EmitCompletionNotice();
    void BeginDownloadFinalization();
    [[nodiscard]] bool StartStorageMove(std::filesystem::path new_save_path);
    [[nodiscard]] bool ShouldPauseOnComplete() const noexcept;
    void FinalizeCompletedFilesForPiece(std::uint32_t piece);
    void InitMissingPieceLayers();
    void RequestMissingPieceLayers(PeerConnection& peer);
    void MaybeOfferSuperSeedPiece(PeerConnection& peer);
    void EnsureSuperSeederInitialized();
    void FlushAndUpdatePeer(PeerConnection& peer);
    void RemovePeer(std::uint64_t peer_id);
    void RequestTrackerAnnounce(TrackerEvent event, std::uint16_t listen_port);
    void SyncTrackersFromTiers();
    void PumpPerTrackerAnnounces(std::chrono::steady_clock::time_point now,
                                 std::uint16_t listen_port);
    [[nodiscard]] std::uint64_t ComputeLeftBytes() const noexcept;
    [[nodiscard]] bool CanUseHolepunch() const noexcept;
    [[nodiscard]] static bool MatchesEndpoint(const PeerConnection& p, const Endpoint& ep) noexcept;
    [[nodiscard]] static Endpoint PeerReachableEndpoint(const PeerConnection& p) noexcept;
    void EmitLog(LogLevel level, LogCategory category, std::string message) const;

    TorrentId id_;
    InfoHash info_hash_;
    std::optional<InfoHash> info_hash_v1_;
    std::optional<Sha256Hash> info_hash_v2_;
    std::string display_name_;
    std::filesystem::path save_path_;
    std::vector<std::vector<std::string>> tracker_tiers_;
    std::array<std::byte, 20> local_peer_id_;
    const SessionSettings* settings_;
    DiskManager* disk_;
    TrackerManager* trackers_;
    Poller* poller_;
    UtpManager* utp_manager_{nullptr};
    WebSeedManager* web_seed_manager_{nullptr};
    RateLimiter* global_dl_limiter_{nullptr};
    RateLimiter* global_ul_limiter_{nullptr};
    std::shared_ptr<const IpFilter> ip_filter_;
    std::atomic<std::uint64_t>* blocked_counter_{nullptr};
    BindConfig bind_cfg_{};

    TorrentState state_{TorrentState::FetchingMetadata};
    std::string error_message_;
    std::optional<TorrentMeta> meta_;
    std::vector<FilePriority> file_priorities_;
    std::unique_ptr<PiecePicker> picker_;
    std::unique_ptr<SuperSeeder> super_seeder_;
    std::unordered_set<std::uint64_t> super_seeding_peers_;
    std::map<std::size_t, std::string> file_path_overrides_;
    std::unique_ptr<MetadataFetcher> metadata_fetcher_;
    PexState pex_state_;
    Choker choker_;
    RateLimiter dl_limiter_;
    RateLimiter ul_limiter_;
    bool sequential_{false};
    bool first_last_piece_priority_{false};
    bool super_seeding_{false};
    bool auto_tmm_{false};
    bool user_paused_{false};
    bool resume_after_check_{true};
    bool resume_after_move_{true};
    std::string category_;
    std::vector<std::string> tags_;
    std::uint32_t queue_position_{0};
    std::int64_t added_unix_time_{0};
    std::int64_t completed_unix_time_{0};
    std::uint64_t seeding_seconds_{0};
    double seeding_accum_sec_{0.0};
    double seed_ratio_override_{-1.0};
    std::int32_t seed_time_override_minutes_{-1};
    std::filesystem::path final_save_path_;
    bool uses_incomplete_ext_{false};
    CompletionModeOverride completion_mode_override_{CompletionModeOverride::Global};
    bool seed_limit_remove_requested_{false};
    bool completion_flush_pending_{false};
    bool download_completion_pending_{false};
    bool completion_announce_pending_{false};
    bool pending_finalize_{false};
    bool completion_notified_{false};
    bool metadata_preview_only_{false};
    std::optional<TorrentMeta> preview_meta_;
    std::function<void(CompletionNotice)> on_completed_;
    std::function<void(LogLevel, LogCategory, std::string)> on_log_;
    TrafficCallback on_traffic_;
    ExternalIpCallback on_external_ip_;
    std::uint32_t dht_seeders_{0};
    std::uint32_t dht_leechers_{0};
    bool has_dht_scrape_{false};

    std::unordered_map<std::uint64_t, std::unique_ptr<PeerConnection>> peers_;
    std::unordered_map<NativeSocketHandle, std::uint64_t> handle_to_peer_;
    std::deque<Endpoint> candidate_peers_;
    std::map<Endpoint, std::chrono::steady_clock::time_point> candidate_cooldowns_;
    std::map<Endpoint, std::chrono::steady_clock::time_point> holepunch_cooldowns_;
    std::set<Endpoint> utp_failed_endpoints_;
    std::set<Endpoint> mse_failed_endpoints_;
    std::uint64_t next_peer_id_{1};

    std::uint64_t uploaded_bytes_{0};
    std::uint64_t downloaded_bytes_{0};
    std::uint64_t wasted_bytes_{0};
    std::uint64_t hashfail_bytes_{0};
    std::uint32_t hashfail_count_{0};
    double total_dl_bps_{0.0};
    double total_ul_bps_{0.0};

    struct WebSeedEntry {
        std::string url;
        std::string status{"Idle"};
        std::uint64_t downloaded_bytes{0};
        std::size_t bytes_window{0};
        double download_bps{0.0};
        bool in_flight{false};
        std::uint32_t active_piece{0};
        std::uint64_t virtual_peer_id{0};
        std::chrono::steady_clock::time_point retry_after{};
        std::uint32_t failures{0};
    };

    struct TrackerRuntimeState {
        std::chrono::steady_clock::time_point next_announce{std::chrono::steady_clock::now()};
        std::uint32_t interval_sec{1800};
        std::uint32_t failure_count{0};
        bool in_flight{false};
    };

    std::vector<TrackerSnapshot> tracker_statuses_;
    std::unordered_map<std::string, TrackerRuntimeState> tracker_runtime_;
    std::vector<WebSeedEntry> web_seeds_;
    bool announced_started_{false};
    bool announced_completed_{false};
    std::chrono::steady_clock::time_point next_announce_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point next_scrape_{std::chrono::steady_clock::now() +
                                                       std::chrono::seconds(2)};
    std::chrono::steady_clock::time_point next_choke_{std::chrono::steady_clock::now()};
    std::chrono::steady_clock::time_point next_pex_{std::chrono::steady_clock::now() +
                                                    std::chrono::seconds(60)};
    std::chrono::steady_clock::time_point last_tick_{std::chrono::steady_clock::now()};
    std::uint32_t announce_interval_sec_{60};

    struct PendingPieceLayerReq {
        Sha256Hash pieces_root{};
        std::uint32_t piece_count{0};
        std::uint32_t next_index{0};
        std::vector<Sha256Hash> collected;
        bool in_flight{false};
        std::uint64_t peer_id{0};
        std::chrono::steady_clock::time_point sent_at{};
    };
    struct PendingBlockRecovery {
        std::uint32_t piece{0};
        Sha256Hash pieces_root{};
        Sha256Hash expected_piece_root{};
        bool pad_to_piece_length{false};
        std::vector<Sha256Hash> local_block_hashes;
        std::uint64_t peer_id{0};
        std::chrono::steady_clock::time_point sent_at{};
    };
    struct OutboundBlockHashReq {
        std::uint64_t peer_id{0};
        Sha256Hash pieces_root{};
        std::uint32_t index{0};
        std::uint32_t length{0};
        std::uint32_t proof_layers{0};
    };

    std::vector<PendingPieceLayerReq> pending_layer_reqs_;
    std::unordered_map<std::uint32_t, PendingBlockRecovery> pending_block_recovery_;
    std::unordered_map<std::uint64_t, OutboundBlockHashReq> outbound_block_hash_reqs_;
    std::uint64_t next_hash_req_tag_{1};
    std::vector<MagnetFileRange> magnet_select_only_;
};

} // namespace harbour
