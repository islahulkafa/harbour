#include <cstddef>
#include <cstdint>
#include <span>

#include "bencode/bencode.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    if (auto res = harbour::DecodeBencode(bytes); res.has_value()) {
        const auto reencoded = harbour::EncodeBencode(*res);
        (void)reencoded;
    }
    return 0;
}
