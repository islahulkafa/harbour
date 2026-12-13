#include <cstddef>
#include <cstdint>
#include <string_view>

#include "session/rss_engine.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    (void)harbour::ParseRssFeedXml(sv);
    return 0;
}
