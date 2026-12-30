#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "peer/peer_client_id.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    constexpr std::size_t kPeerIdSize = 20;
    if (size >= kPeerIdSize) {
        const auto id =
            std::as_bytes(std::span<const std::uint8_t, kPeerIdSize>(data, kPeerIdSize));
        const std::string_view version(reinterpret_cast<const char*>(data + kPeerIdSize),
                                       size - kPeerIdSize);
        (void)harbour::DecodePeerClientName(id, version);
        (void)harbour::DecodePeerClientName(id);
    }
    return 0;
}
