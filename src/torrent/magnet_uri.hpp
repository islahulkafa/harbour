#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "torrent/torrent_meta.hpp"

namespace harbour {

struct MagnetUri {
    InfoHash info_hash{};
    std::string display_name;
    std::vector<std::string> trackers;
    std::vector<std::string> peer_hints;
    std::vector<std::string> web_seeds;
};

[[nodiscard]] Result<MagnetUri> ParseMagnetUri(std::string_view uri);
[[nodiscard]] std::string FormatMagnetUri(
    const InfoHash& info_hash,
    std::string_view display_name = {},
    std::span<const std::string> trackers = {}
);

} // namespace harbour
