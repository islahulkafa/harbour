#include <cstddef>
#include <cstdint>
#include <span>

#include "peer/extension_protocol.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    const auto payload = std::as_bytes(std::span(data + 1U, size - 1U));
    switch (data[0] % 4U) {
    case 0:
        (void)harbour::ParseExtendedHandshake(payload);
        break;
    case 1:
        (void)harbour::ParseMetadataMessage(payload);
        break;
    case 2:
        (void)harbour::ParsePexMessage(payload);
        break;
    default:
        (void)harbour::ParseHolepunchMessage(payload);
        break;
    }
    return 0;
}
