#include <cstddef>
#include <cstdint>
#include <span>

#include "torrent/resume_data.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    (void)harbour::DecodeResumeData(bytes);
    return 0;
}
