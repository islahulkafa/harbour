#include <cstddef>
#include <cstdint>
#include <string_view>

#include "api/http_server.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    std::size_t consumed = 0;
    if (auto res = harbour::ParseHttpRequest(input, consumed, 65536U); res.has_value() && res->has_value()) {
        harbour::HttpServerResponse resp;
        resp.status_code = 200;
        resp.body = (*res)->path;
        const std::string wire = harbour::SerializeHttpResponse(resp, (*res)->path, true);
        (void)wire;
    }
    return 0;
}
