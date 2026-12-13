#include <cstddef>
#include <cstdint>
#include <span>

#include "peer/extension_protocol.hpp"
#include "peer/peer_codec.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::uint8_t mode = data[0] % 6U;
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data + 1, size - 1));

    switch (mode) {
    case 0: {
        harbour::PeerHandshake hs;
        (void)harbour::TryDecodeHandshake(bytes, hs);
        break;
    }
    case 1: {
        std::size_t consumed = 0;
        (void)harbour::TryDecodeWireMessage(bytes, consumed);
        break;
    }
    case 2:
        (void)harbour::ParseExtendedHandshake(bytes);
        break;
    case 3:
        (void)harbour::ParseMetadataMessage(bytes);
        break;
    case 4:
        (void)harbour::ParsePexMessage(bytes);
        break;
    default:
        (void)harbour::ParseHolepunchMessage(bytes);
        break;
    }
    return 0;
}
