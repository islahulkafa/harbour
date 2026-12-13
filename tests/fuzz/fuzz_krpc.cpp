#include <cstddef>
#include <cstdint>
#include <span>

#include "dht/krpc_codec.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    (void)harbour::KrpcCodec::Parse(bytes);
    return 0;
}
