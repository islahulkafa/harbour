#include "session/search_engine.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view xml(reinterpret_cast<const char*>(data), size);
    if (auto feed = harbour::ParseTorznabFeed(xml, "test", "Test")) {
        (void)harbour::DeduplicateSearchResults(std::move(*feed));
    }
    (void)harbour::ParseTorznabCaps(xml);
    (void)harbour::DecodeSearchIndexers(std::as_bytes(std::span(data, size)));
    return 0;
}
