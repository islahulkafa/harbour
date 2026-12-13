#include <cstddef>
#include <cstdint>
#include <string_view>

#include "api/json.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    if (auto res = harbour::ParseJson(input); res.has_value()) {
        const std::string encoded = harbour::SerializeJson(*res);
        (void)encoded;
    }
    return 0;
}
