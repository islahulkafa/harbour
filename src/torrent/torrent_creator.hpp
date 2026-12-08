#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct TorrentCreateOptions {
    std::filesystem::path source_path;
    std::vector<std::vector<std::string>> tracker_tiers;
    std::vector<std::string> web_seeds;
    std::uint32_t piece_length{0};
    TorrentVersion version{TorrentVersion::Hybrid};
    bool is_private{false};
    std::string comment;
    std::string created_by{"Harbour"};
};

using TorrentCreateProgressCb = std::function<void(std::uint64_t bytes_done, std::uint64_t total_bytes)>;

[[nodiscard]] std::uint32_t AutoSelectPieceLength(std::uint64_t total_bytes) noexcept;

[[nodiscard]] Result<std::vector<std::byte>> CreateTorrentBytes(
    const TorrentCreateOptions& opts,
    const TorrentCreateProgressCb& progress_cb = {},
    std::stop_token stop_token = {}
);

} // namespace harbour
