#include <cstddef>
#include <cstdint>
#include <span>

#include "core/inflate.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    constexpr std::size_t kCap = 65536U;
    (void)harbour::InflateRaw(bytes, kCap);
    (void)harbour::InflateZlib(bytes, kCap);
    (void)harbour::InflateGzip(bytes, kCap);
    return 0;
}
