#include <cstddef>
#include <cstdint>
#include <string_view>

#include "torrent/magnet_uri.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (auto res = harbour::ParseMagnetUri(sv); res.has_value()) {
        const auto formatted = harbour::FormatMagnetUri(res->info_hash_v1, res->info_hash_v2,
                                                        res->display_name, res->trackers);
        (void)formatted;
    }
    return 0;
}
