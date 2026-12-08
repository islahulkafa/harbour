#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "crypto/error.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct ResumeData {
    InfoHash info_hash{};
    std::string name;
    std::string save_path;
    std::vector<bool> have_pieces;
    std::vector<FilePriority> file_priorities;
    std::uint64_t uploaded_bytes{0};
    std::uint64_t downloaded_bytes{0};
    bool paused{false};
    bool sequential{false};
    std::vector<std::string> trackers;
    std::int64_t saved_unix_time{0};
};

[[nodiscard]] std::vector<std::byte> EncodeResumeData(const ResumeData& resume);
[[nodiscard]] Result<ResumeData> DecodeResumeData(std::span<const std::byte> data);

} // namespace harbour
