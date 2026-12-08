#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "storage/disk_manager.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

enum class TorrentState {
    Checking,
    FetchingMetadata,
    Downloading,
    Seeding,
    Paused,
    Error
};

struct PeerSnapshot {
    std::string address;
    std::string client;
    double download_bps{0.0};
    double upload_bps{0.0};
    double progress{0.0};
    bool encrypted{false};
    bool choked_by_peer{true};
    bool choking_peer{true};
};

struct TrackerSnapshot {
    std::string url;
    std::string status;
    std::uint32_t seeders{0};
    std::uint32_t leechers{0};
};

struct FileSnapshot {
    std::string relative_path;
    std::uint64_t length{0};
    std::uint64_t completed_bytes{0};
    FilePriority priority{FilePriority::Normal};
};

struct TorrentSnapshot {
    TorrentId id{0};
    std::string info_hash_hex;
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
    double progress{0.0};
    double download_bps{0.0};
    double upload_bps{0.0};
    std::int64_t eta_seconds{-1};
    std::uint32_t connected_peers{0};
    std::uint32_t connected_seeds{0};
    std::uint32_t piece_count{0};
    std::uint32_t piece_length{0};
    bool is_private{false};
    bool sequential{false};
    std::vector<bool> have_pieces;
    std::vector<std::uint32_t> piece_availability;
    std::vector<PeerSnapshot> peers;
    std::vector<TrackerSnapshot> trackers;
    std::vector<FileSnapshot> files;
};

struct SessionSnapshot {
    std::uint16_t listen_port{0};
    double total_download_bps{0.0};
    double total_upload_bps{0.0};
    std::size_t dht_nodes{0};
    std::vector<TorrentSnapshot> torrents;
};

} // namespace harbour
