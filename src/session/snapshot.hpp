#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "peer/peer_wire_transport.hpp"
#include "session/rss_engine.hpp"
#include "session/search_engine.hpp"
#include "session/session_log.hpp"
#include "session/session_stats.hpp"
#include "session/settings.hpp"
#include "storage/disk_manager.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

enum class TorrentState { Checking, FetchingMetadata, Downloading, Seeding, Queued, Paused, Error };

struct PeerSnapshot {
    std::string address;
    std::string client;
    double download_bps{0.0};
    double upload_bps{0.0};
    double progress{0.0};
    bool encrypted{false};
    bool is_ipv6{false};
    TransportKind transport{TransportKind::Tcp};
    bool choked_by_peer{true};
    bool choking_peer{true};
    bool am_interested{false};
    bool peer_interested{false};
    bool incoming{false};
    bool snubbed{false};
    bool supports_v2{false};
    bool supports_holepunch{false};
    bool upload_only{false};
};

struct TrackerSnapshot {
    std::string url;
    std::string status;
    std::uint32_t seeders{0};
    std::uint32_t leechers{0};
    std::uint32_t completed{0};
    bool has_scrape{false};
};

struct WebSeedSnapshot {
    std::string url;
    std::string status;
    double download_bps{0.0};
    std::uint64_t downloaded_bytes{0};
};

struct FileSnapshot {
    std::string relative_path;
    std::uint64_t length{0};
    std::uint64_t completed_bytes{0};
    FilePriority priority{FilePriority::Normal};
};

struct TorrentSnapshot {
    TorrentId id{0};
    TorrentVersion version{TorrentVersion::V1};
    std::string info_hash_hex;
    std::string info_hash_v2_hex;
    std::string magnet_uri;
    std::string name;
    std::string save_path;
    TorrentState state{TorrentState::Downloading};
    std::string error_message;
    std::uint64_t total_bytes{0};
    std::uint64_t wanted_bytes{0};
    std::uint64_t verified_bytes{0};
    std::uint64_t uploaded_bytes{0};
    std::uint64_t downloaded_bytes{0};
    std::uint64_t wasted_bytes{0};
    std::uint64_t hashfail_bytes{0};
    std::uint32_t hashfail_count{0};
    double progress{0.0};
    double download_bps{0.0};
    double upload_bps{0.0};
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    double seed_ratio_override{-1.0};
    std::int32_t seed_time_override_minutes{-1};
    CompletionModeOverride completion_mode_override{CompletionModeOverride::Global};
    std::int64_t eta_seconds{-1};
    std::uint32_t connected_peers{0};
    std::uint32_t connected_seeds{0};
    std::uint32_t total_seeders{0};
    std::uint32_t total_leechers{0};
    bool has_swarm_counts{false};
    std::uint32_t piece_count{0};
    std::uint32_t piece_length{0};
    bool is_private{false};
    bool sequential{false};
    bool first_last_piece_priority{false};
    bool super_seeding{false};
    bool auto_tmm{false};
    std::string category;
    std::vector<std::string> tags;
    std::uint32_t queue_position{0};
    std::int64_t added_unix_time{0};
    std::int64_t completed_unix_time{0};
    double availability{0.0};
    std::uint64_t seeding_seconds{0};
    std::vector<bool> have_pieces;
    std::vector<std::uint32_t> piece_availability;
    std::vector<PeerSnapshot> peers;
    std::vector<TrackerSnapshot> trackers;
    std::vector<WebSeedSnapshot> web_seeds;
    std::vector<FileSnapshot> files;
};

struct CompletionNotice {
    TorrentId torrent_id{0};
    std::string name;
    std::string content_path;
    std::string save_path;
    std::string info_hash_hex;
    std::string category;
    std::vector<std::string> tags;
};

struct SessionSnapshot {
    std::uint16_t listen_port{0};
    double total_download_bps{0.0};
    double total_upload_bps{0.0};
    std::size_t dht_nodes{0};
    std::size_t dht_nodes_v4{0};
    std::size_t dht_nodes_v6{0};
    bool proxy_active{false};
    std::string bound_interface;
    bool kill_switch_active{false};
    std::size_t ip_filter_rules{0};
    std::uint64_t ip_filter_blocked_count{0};
    std::size_t banned_peer_count{0};
    bool alt_speed_active{false};
    std::uint64_t effective_download_limit_bps{0};
    std::uint64_t effective_upload_limit_bps{0};
    DiskStats disk_stats{};
    std::optional<std::uint64_t> download_dir_free_bytes;
    GlobalStatsSnapshot global_stats{};
    RssSnapshot rss{};
    SearchSnapshot search{};
    std::uint64_t log_generation{0};
    std::shared_ptr<const std::vector<LogEntry>> log_entries;
    std::string preview_info_hash_hex;
    std::shared_ptr<const TorrentMeta> preview_meta;
    std::vector<TorrentSnapshot> torrents;
};

} // namespace harbour
