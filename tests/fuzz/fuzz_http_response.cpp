#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "tracker/http_client.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size != 0U) {
        (void)harbour::ParseHttpResponse(std::as_bytes(std::span(data, size)));
        (void)harbour::ParseRetryAfterSeconds(
            std::string_view(reinterpret_cast<const char*>(data), size));
    }
    return 0;
}
