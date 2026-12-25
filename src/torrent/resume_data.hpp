#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "crypto/sha256.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct ResumeData {
    InfoHash info_hash{};
    std::optional<Sha256Hash> info_hash_v2;
    std::map<Sha256Hash, std::vector<Sha256Hash>> piece_layers;
    std::string name;
    std::string save_path;
    std::vector<bool> have_pieces;
    std::vector<FilePriority> file_priorities;
    std::uint64_t uploaded_bytes{0};
    std::uint64_t downloaded_bytes{0};
    bool paused{false};
    bool sequential{false};
    std::vector<std::string> trackers;
    std::int64_t added_unix_time{0};
    std::int64_t completed_unix_time{0};
    std::int64_t saved_unix_time{0};
    std::string category;
    std::vector<std::string> tags;
    std::uint32_t queue_position{0};
    std::uint64_t seeding_seconds{0};
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    std::vector<std::string> web_seeds;
    double seed_ratio_override{-1.0};
    std::int32_t seed_time_override_minutes{-1};
    std::uint8_t completion_mode_override{0};
    bool completion_pending{false};
    std::string final_save_path;
    bool uses_incomplete_ext{false};
    bool first_last_piece_priority{false};
    bool super_seeding{false};
    bool auto_tmm{false};
    std::map<std::size_t, std::string> file_path_overrides;
};

[[nodiscard]] std::vector<std::byte> EncodeResumeData(const ResumeData& resume);
[[nodiscard]] Result<ResumeData> DecodeResumeData(std::span<const std::byte> data);

} // namespace harbour
