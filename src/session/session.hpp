#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

#include "crypto/error.hpp"
#include "dht/dht_node.hpp"
#include "net/ip_filter.hpp"
#include "net/utp_manager.hpp"
#include "net/web_seed_manager.hpp"
#include "peer/peer_connection.hpp"
#include "platform/network_interface.hpp"
#include "platform/poller.hpp"
#include "platform/socket.hpp"
#include "session/automation.hpp"
#include "session/lsd_service.hpp"
#include "session/port_mapper.hpp"
#include "session/rss_engine.hpp"
#include "session/session_log.hpp"
#include "session/session_stats.hpp"
#include "session/settings.hpp"
#include "session/snapshot.hpp"
#include "session/torrent_session.hpp"
#include "storage/disk_manager.hpp"
#include "swarm/rate_limiter.hpp"
#include "torrent/magnet_uri.hpp"
#include "torrent/torrent_meta.hpp"
#include "tracker/tracker_manager.hpp"

namespace harbour {

enum class QueueMove : std::uint8_t { Top = 0, Up = 1, Down = 2, Bottom = 3 };

class Session {
public:
    explicit Session(SessionSettings settings = {});
    ~Session() noexcept;

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    [[nodiscard]] Result<void> Start();
    void Stop() noexcept;

    [[nodiscard]] std::uint16_t ListenPort() const noexcept { return bound_listen_port_.load(); }
    void SetSnapshotCallback(std::function<void()> callback);

    [[nodiscard]] Result<TorrentId>
    AddTorrentBytes(std::span<const std::byte> torrent_bytes, std::filesystem::path save_path = {},
                    std::vector<FilePriority> priorities = {}, std::string category = {},
                    std::optional<bool> auto_tmm = std::nullopt, bool start_paused = false,
                    CompletionModeOverride completion_mode = CompletionModeOverride::Global);
    [[nodiscard]] Result<TorrentId>
    AddTorrentFile(const std::filesystem::path& torrent_path, std::filesystem::path save_path = {},
                   std::vector<FilePriority> priorities = {}, std::string category = {},
                   std::optional<bool> auto_tmm = std::nullopt, bool start_paused = false,
                   CompletionModeOverride completion_mode = CompletionModeOverride::Global);
    [[nodiscard]] Result<TorrentId>
    AddTorrentMeta(TorrentMeta meta, std::filesystem::path save_path = {},
                   std::vector<FilePriority> priorities = {}, std::string category = {},
                   std::optional<bool> auto_tmm = std::nullopt, bool start_paused = false,
                   CompletionModeOverride completion_mode = CompletionModeOverride::Global);
    [[nodiscard]] Result<TorrentId>
    AddMagnet(std::string_view magnet_uri, std::filesystem::path save_path = {},
              std::string category = {}, std::optional<bool> auto_tmm = std::nullopt,
              bool start_paused = false,
              CompletionModeOverride completion_mode = CompletionModeOverride::Global);
    void StartMagnetMetadataPreview(std::string magnet_uri);
    void CancelMagnetMetadataPreview();

    void PauseTorrent(TorrentId id);
    void ResumeTorrent(TorrentId id);
    void RemoveTorrent(TorrentId id, bool delete_files = false);
    void SetFilePriorities(TorrentId id, std::vector<FilePriority> priorities);
    void SetSequential(TorrentId id, bool sequential);
    void SetFirstLastPiecePriority(TorrentId id, bool enabled);
    void SetSuperSeeding(TorrentId id, bool enabled);
    void RenameTorrent(TorrentId id, std::string new_name);
    void RenameTorrentFile(TorrentId id, std::size_t file_index,
                           std::filesystem::path new_relative_path);
    [[nodiscard]] Result<std::vector<std::byte>> ExportTorrentBytes(TorrentId id);
    void ForceRecheck(TorrentId id);
    void ForceReannounce(TorrentId id);
    void ForceScrape(TorrentId id);
    void MoveStorage(TorrentId id, std::filesystem::path new_save_path);
    void SetTorrentCategory(TorrentId id, std::string category);
    void SetTorrentAutoTmm(TorrentId id, bool enabled);
    void AddTorrentTag(TorrentId id, std::string tag);
    void RemoveTorrentTag(TorrentId id, std::string tag);
    void MoveTorrentQueue(TorrentId id, QueueMove move);
    void AddCategory(CategoryConfig category);
    void RemoveCategory(std::string name);
    void AddGlobalTag(std::string tag);
    void RemoveGlobalTag(std::string tag);
    void SetTorrentRateLimits(TorrentId id, std::uint64_t download_bps, std::uint64_t upload_bps);
    void SetTorrentTrackers(TorrentId id, std::vector<std::vector<std::string>> tiers);
    void SetTorrentWebSeeds(TorrentId id, std::vector<std::string> urls);
    void AddTorrentPeer(TorrentId id, Endpoint ep);
    void RequestHolepunch(TorrentId id, Endpoint relay, Endpoint target);
    void BanPeerIp(std::string ip_str);
    void ClearBannedPeers();
    void SetAltSpeedEnabled(bool enabled);
    void SetGlobalRateLimits(std::optional<std::uint64_t> download_bps,
                             std::optional<std::uint64_t> upload_bps);
    void SetTorrentSeedingOverrides(TorrentId id, double ratio, std::int32_t time_minutes);
    void SetTorrentCompletionMode(TorrentId id, CompletionModeOverride mode);
    void ClearLog();
    void AppendLog(LogLevel level, LogCategory category, std::string message);
    void ResetLifetimeStats();
    void UpsertSearchIndexer(TorznabIndexerConfig config);
    void RemoveSearchIndexer(std::string id);
    void TestSearchIndexer(std::string id);
    void StartTorznabSearch(std::string query, std::string category = {},
                            std::vector<std::string> indexer_ids = {});
    void ClearTorznabSearch();
    void DownloadSearchResult(std::string id, std::string category = {}, bool paused = false);
    void AddRssFeed(std::string url, std::uint32_t refresh_minutes = 15);
    void RemoveRssFeed(std::string url);
    void RefreshRssFeed(std::string url);
    void RefreshAllRssFeeds();
    void UpsertRssRule(RssRule rule);
    void RemoveRssRule(std::string name);
    void DownloadRssArticle(std::string feed_url, std::string guid);
    void SetRssArticleDownloaded(std::string feed_url, std::string guid, bool downloaded);
    [[nodiscard]] std::vector<CompletionNotice> PopCompletionNotices();
    void UpdateSettings(SessionSettings settings);

    using InterfaceEnumerator = std::function<std::vector<NetworkInterfaceInfo>()>;
    void SetInterfaceEnumerator(InterfaceEnumerator enumerator);

    [[nodiscard]] std::shared_ptr<const SessionSnapshot> GetSnapshot() const;
    [[nodiscard]] SessionSettings CurrentSettings() const;
    [[nodiscard]] static std::filesystem::path
    ResolveAutoTmmPath(std::string_view category, std::span<const CategoryConfig> categories,
                       const std::filesystem::path& default_download_dir);

private:
    struct CmdAddTorrent {
        TorrentId id{0};
        TorrentMeta meta;
        std::filesystem::path save_path;
        std::vector<FilePriority> priorities;
        std::string category;
        bool auto_tmm{false};
        bool start_paused{false};
        CompletionModeOverride completion_mode{CompletionModeOverride::Global};
    };
    struct CmdAddMagnet {
        TorrentId id{0};
        MagnetUri magnet;
        std::filesystem::path save_path;
        std::string category;
        bool auto_tmm{false};
        bool start_paused{false};
        CompletionModeOverride completion_mode{CompletionModeOverride::Global};
    };
    struct CmdPause {
        TorrentId id{0};
    };
    struct CmdResume {
        TorrentId id{0};
    };
    struct CmdRemove {
        TorrentId id{0};
        bool delete_files{false};
    };
    struct CmdSetPriorities {
        TorrentId id{0};
        std::vector<FilePriority> priorities;
    };
    struct CmdSetSequential {
        TorrentId id{0};
        bool sequential{false};
    };
    struct CmdSetFirstLast {
        TorrentId id{0};
        bool enabled{false};
    };
    struct CmdSetSuperSeeding {
        TorrentId id{0};
        bool enabled{false};
    };
    struct CmdRenameTorrent {
        TorrentId id{0};
        std::string new_name;
    };
    struct CmdRenameTorrentFile {
        TorrentId id{0};
        std::size_t file_index{0};
        std::filesystem::path new_relative_path;
    };
    struct CmdExportTorrent {
        TorrentId id{0};
        std::shared_ptr<std::promise<Result<std::vector<std::byte>>>> promise;
    };
    struct CmdForceRecheck {
        TorrentId id{0};
    };
    struct CmdForceReannounce {
        TorrentId id{0};
    };
    struct CmdForceScrape {
        TorrentId id{0};
    };
    struct CmdMoveStorage {
        TorrentId id{0};
        std::filesystem::path new_save_path;
    };
    struct CmdSetTorrentCategory {
        TorrentId id{0};
        std::string category;
    };
    struct CmdSetAutoTmm {
        TorrentId id{0};
        bool enabled{false};
    };
    struct CmdAddTorrentTag {
        TorrentId id{0};
        std::string tag;
    };
    struct CmdRemoveTorrentTag {
        TorrentId id{0};
        std::string tag;
    };
    struct CmdMoveTorrentQueue {
        TorrentId id{0};
        QueueMove move{QueueMove::Up};
    };
    struct CmdAddCategory {
        CategoryConfig category;
    };
    struct CmdRemoveCategory {
        std::string name;
    };
    struct CmdAddGlobalTag {
        std::string tag;
    };
    struct CmdRemoveGlobalTag {
        std::string tag;
    };
    struct CmdSetRateLimits {
        TorrentId id{0};
        std::uint64_t dl_bps{0};
        std::uint64_t ul_bps{0};
    };
    struct CmdSetTrackers {
        TorrentId id{0};
        std::vector<std::vector<std::string>> tiers;
    };
    struct CmdSetWebSeeds {
        TorrentId id{0};
        std::vector<std::string> urls;
    };
    struct CmdAddPeer {
        TorrentId id{0};
        Endpoint ep;
    };
    struct CmdRequestHolepunch {
        TorrentId id{0};
        Endpoint relay;
        Endpoint target;
    };
    struct CmdBanIp {
        std::string ip;
    };
    struct CmdClearBannedIps {};
    struct CmdSetAltSpeed {
        bool enabled{false};
    };
    struct CmdSetGlobalRateLimits {
        std::optional<std::uint64_t> dl_bps;
        std::optional<std::uint64_t> ul_bps;
    };
    struct CmdSetCompletionMode {
        TorrentId id;
        CompletionModeOverride mode;
    };
    struct CmdSetSeedingOverrides {
        TorrentId id{0};
        double ratio{-1.0};
        std::int32_t time_min{-1};
    };
    struct CmdUpdateSettings {
        SessionSettings settings;
    };
    struct CmdClearLog {};
    struct CmdResetLifetimeStats {};
    struct CmdStartMetadataPreview {
        std::string magnet_uri;
    };
    struct CmdCancelMetadataPreview {};
    struct CmdAddRssFeed {
        std::string url;
        std::uint32_t refresh_minutes{15};
    };
    struct CmdRemoveRssFeed {
        std::string url;
    };
    struct CmdRefreshRssFeed {
        std::string url;
    };
    struct CmdUpsertRssRule {
        RssRule rule;
    };
    struct CmdRemoveRssRule {
        std::string name;
    };
    struct CmdDownloadRssArticle {
        std::string feed_url;
        std::string guid;
    };
    struct CmdSetRssArticleDownloaded {
        std::string feed_url;
        std::string guid;
        bool downloaded{false};
    };

    using Command = std::variant<
        CmdAddTorrent, CmdAddMagnet, CmdPause, CmdResume, CmdRemove, CmdSetPriorities,
        CmdSetSequential, CmdSetFirstLast, CmdSetSuperSeeding, CmdRenameTorrent,
        CmdRenameTorrentFile, CmdExportTorrent, CmdForceRecheck, CmdForceReannounce, CmdForceScrape,
        CmdMoveStorage, CmdSetTorrentCategory, CmdSetAutoTmm, CmdAddTorrentTag, CmdRemoveTorrentTag,
        CmdMoveTorrentQueue, CmdAddCategory, CmdRemoveCategory, CmdAddGlobalTag, CmdRemoveGlobalTag,
        CmdSetRateLimits, CmdSetTrackers, CmdSetWebSeeds, CmdAddPeer, CmdRequestHolepunch, CmdBanIp,
        CmdClearBannedIps, CmdSetAltSpeed, CmdSetGlobalRateLimits, CmdSetSeedingOverrides,
        CmdSetCompletionMode, CmdUpdateSettings, CmdClearLog, CmdResetLifetimeStats,
        CmdStartMetadataPreview, CmdCancelMetadataPreview, CmdAddRssFeed, CmdRemoveRssFeed,
        CmdRefreshRssFeed, CmdUpsertRssRule, CmdRemoveRssRule, CmdDownloadRssArticle,
        CmdSetRssArticleDownloaded>;

    void EnqueueCommand(Command cmd);
    void ReactorLoop(std::stop_token stop_token);
    void ProcessCommands();
    [[nodiscard]] std::vector<NetworkInterfaceInfo> EnumerateCurrentInterfaces() const;
    bool EvaluateBindInterface();
    [[nodiscard]] Result<void> RebuildTcpListeners();
    void RegeneratePeerId();
    void ApplyNetworkSettings(bool force_rebind_sockets = false);
    void ApplyEffectiveRateLimits();
    void WireTorrentCallbacks(TorrentSession& ts);
    void OnTorrentCompleted(CompletionNotice notice);
    void RebalanceQueue();
    [[nodiscard]] std::uint32_t NextQueuePosition() const noexcept;
    void AcceptInbound(std::optional<NativeSocket>& listener);
    void ProcessUdpSocket(std::optional<NativeSocket>& sock, DhtNode* dht_node);
    void StartDhtLookups(const InfoHash& hash, std::optional<InfoHash> sec_hash = std::nullopt);
    void ProcessAcceptedUtp();
    void ProcessPendingInbound(NativeSocketHandle handle, PollEvents events);
    enum class InboundStep { Waiting, Attached, Failed };
    [[nodiscard]] InboundStep StepInboundHandshake(PeerConnection& peer);
    void PublishSnapshot();
    void LoadPersistedState();
    void SaveAllState();
    void LoadStatsState();
    void SaveStatsState() const;
    void LoadRssState();
    void SaveRssState() const;
    struct RssFeedRuntime {
        RssFeedConfig config;
        std::vector<RssArticle> articles;
        bool updating{false};
        std::string status{"Idle"};
        std::uint64_t error_seq{0};
        std::chrono::steady_clock::time_point last_poll{};
    };
    void EvaluateRssRulesForFeed(RssFeedRuntime& feed);
    void IngestRssTarget(std::string feed_url, std::string guid, std::string torrent_url,
                         std::string category, std::string save_path, bool add_paused);
    [[nodiscard]] std::optional<DhtPersistedState> LoadDhtState() const;
    void SaveDhtState() const;
    void StartDhtBootstrapAsync();
    void DrainDhtBootstrapSeeds();
    void SaveTorrentFiles(const TorrentSession& ts);
    void RelocateAutoTmmTorrent(TorrentSession& ts);
    void DeleteTorrentStateFiles(const InfoHash& hash);
    [[nodiscard]] TorrentSession* FindTorrentByHash(const InfoHash& hash,
                                                    bool include_preview = false);
    [[nodiscard]] std::unique_ptr<TorrentSession>
    CreateMagnetTorrentSession(TorrentId id, const MagnetUri& magnet,
                               std::filesystem::path save_path, std::string category);

    mutable std::mutex settings_mutex_;
    SessionSettings settings_;
    std::array<std::byte, 20> local_peer_id_{};

    std::atomic<bool> started_{false};
    std::atomic<std::uint16_t> bound_listen_port_{0};
    std::atomic<TorrentId> next_torrent_id_{1};

    std::optional<Poller> poller_;
    std::optional<NativeSocket> listener_;
    std::optional<NativeSocket> listener_v6_;
    std::optional<NativeSocket> udp_socket_;
    std::optional<NativeSocket> udp_socket_v6_;
    std::unique_ptr<UtpManager> utp_;
    std::unique_ptr<DhtNode> dht_;
    std::unique_ptr<DhtNode> dht_v6_;
    std::unique_ptr<LsdService> lsd_;
    std::unique_ptr<PortMapper> port_mapper_;
    std::unique_ptr<DiskManager> disk_;
    std::unique_ptr<TrackerManager> trackers_;
    std::unique_ptr<WebSeedManager> web_seeds_;
    SearchEngine search_{*this};
    std::unique_ptr<RssManager> rss_;
    std::vector<RssFeedRuntime> rss_feeds_;
    std::vector<RssRule> rss_rules_;
    BandwidthScheduler scheduler_;
    std::unique_ptr<CompletionCommandRunner> cmd_runner_;

    std::shared_ptr<const IpFilter> ip_filter_;
    std::atomic<std::uint64_t> ip_filter_blocked_count_{0};
    mutable std::mutex iface_enum_mutex_;
    InterfaceEnumerator iface_enumerator_;
    BindConfig bind_cfg_{};
    bool kill_switch_active_{false};

    std::unordered_map<TorrentId, std::unique_ptr<TorrentSession>> torrents_;
    std::unique_ptr<TorrentSession> metadata_preview_;
    std::string cached_preview_hash_;
    std::shared_ptr<const TorrentMeta> cached_preview_meta_;
    std::unordered_map<NativeSocketHandle, std::unique_ptr<PeerConnection>> pending_inbound_;
    std::vector<std::unique_ptr<PeerConnection>> pending_inbound_utp_;
    std::uint64_t next_inbound_id_{1000000};

    RateLimiter global_dl_limiter_;
    RateLimiter global_ul_limiter_;

    std::mutex cmd_mutex_;
    std::vector<Command> commands_;

    mutable std::mutex snapshot_mutex_;
    std::shared_ptr<const SessionSnapshot> snapshot_;
    std::function<void()> snapshot_callback_;
    SessionLog log_;
    LifetimeStats lifetime_stats_{};
    std::uint64_t session_downloaded_bytes_{0};
    std::uint64_t session_uploaded_bytes_{0};
    std::uint64_t session_wasted_bytes_{0};
    std::uint64_t session_hashfail_bytes_{0};
    std::uint64_t session_hashfail_count_{0};
    std::uint64_t cached_log_generation_{0};
    std::shared_ptr<const std::vector<LogEntry>> cached_log_entries_{
        std::make_shared<const std::vector<LogEntry>>()};
    std::filesystem::path cached_disk_space_dir_;
    std::optional<std::uint64_t> cached_download_dir_free_bytes_;
    std::chrono::steady_clock::time_point last_disk_space_check_{};
    std::mutex notices_mutex_;
    std::vector<CompletionNotice> pending_notices_;

    std::mutex dht_seeds_mutex_;
    std::vector<Endpoint> pending_dht_seeds_;
    std::jthread dht_bootstrap_thread_;

    std::jthread reactor_thread_;
};

} // namespace harbour
