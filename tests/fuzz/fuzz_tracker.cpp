#include <cstddef>
#include <cstdint>
#include <span>

#include "tracker/http_tracker.hpp"
#include "tracker/udp_tracker.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    const auto payload = std::as_bytes(std::span(data + 1U, size - 1U));
    constexpr std::uint32_t kTransaction = 42U;
    switch (data[0] % 6U) {
    case 0:
        (void)harbour::ParseHttpTrackerResponse(payload);
        break;
    case 1:
        (void)harbour::ParseHttpScrapeResponse(payload, {});
        break;
    case 2:
        (void)harbour::UdpTrackerCodec::ParseConnectResponse(payload, kTransaction);
        break;
    case 3:
        (void)harbour::UdpTrackerCodec::ParseAnnounceResponse(payload, kTransaction, false);
        break;
    case 4:
        (void)harbour::UdpTrackerCodec::ParseAnnounceResponse(payload, kTransaction, true);
        break;
    default:
        (void)harbour::UdpTrackerCodec::ParseScrapeResponse(payload, kTransaction, 1U);
        break;
    }
    return 0;
}
