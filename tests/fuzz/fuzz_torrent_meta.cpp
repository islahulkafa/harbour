#include <cstddef>
#include <cstdint>
#include <span>

#include "torrent/torrent_meta.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    auto res = harbour::ParseTorrentBytes(bytes);
    (void)res;
    return 0;
}
