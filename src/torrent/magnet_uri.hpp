#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct MagnetFileRange {
    std::size_t first{0};
    std::size_t last{0};

    [[nodiscard]] bool operator==(const MagnetFileRange&) const = default;
};

struct MagnetUri {
    InfoHash info_hash{};
    std::optional<InfoHash> info_hash_v1;
    std::optional<Sha256Hash> info_hash_v2;
    std::string display_name;
    std::vector<std::string> trackers;
    std::vector<std::string> peer_hints;
    std::vector<std::string> web_seeds;
    std::vector<MagnetFileRange> select_only;
};

[[nodiscard]] Result<MagnetUri> ParseMagnetUri(std::string_view uri);
[[nodiscard]] bool IsFileSelectedByMagnet(std::size_t file_index,
                                          std::span<const MagnetFileRange> ranges) noexcept;
[[nodiscard]] std::vector<FilePriority>
BuildFilePrioritiesFromMagnet(const TorrentMeta& meta, std::span<const MagnetFileRange> ranges);
[[nodiscard]] std::vector<MagnetFileRange>
ComputeMagnetSelectOnlyRanges(const TorrentMeta& meta, std::span<const FilePriority> priorities);

[[nodiscard]] std::string FormatMagnetUri(const InfoHash& info_hash,
                                          std::string_view display_name = {},
                                          std::span<const std::string> trackers = {},
                                          std::span<const MagnetFileRange> select_only = {});
[[nodiscard]] std::string FormatMagnetUri(const std::optional<InfoHash>& v1_hash,
                                          const std::optional<Sha256Hash>& v2_hash,
                                          std::string_view display_name = {},
                                          std::span<const std::string> trackers = {},
                                          std::span<const MagnetFileRange> select_only = {});

} // namespace harbour
