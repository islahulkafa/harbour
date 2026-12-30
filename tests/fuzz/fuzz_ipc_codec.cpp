#include <cstddef>
#include <cstdint>
#include <string_view>

#include "ui/layout/ipc_codec.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    const auto args = harbour::DecodeIpcArgs(input);
    (void)harbour::EncodeIpcArgs(args);
    return 0;
}
