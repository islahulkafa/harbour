#include <cstddef>
#include <cstdint>
#include <span>

#include "net/utp_codec.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    (void)harbour::IsLikelyUtpPacket(bytes);
    (void)harbour::DecodeUtpPacket(bytes);
    return 0;
}
