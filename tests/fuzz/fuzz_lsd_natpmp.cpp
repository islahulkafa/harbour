#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/rust_ffi.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    const HarbourFfiByteView input{data + 1U, size - 1U};
    harbour::ffi::ScopedFfiBytes out;
    switch (data[0] % 4U) {
    case 0: {
        std::uint16_t port = 0;
        (void)harbour_rs_lsd_parse(input, {}, &port, &out.raw);
        break;
    }
    case 1: {
        HarbourNatPmpMapping mapping{};
        (void)harbour_rs_natpmp_parse(input, &mapping, &out.raw);
        break;
    }
    case 2:
        (void)harbour_rs_upnp_ssdp_location(input, &out.raw);
        break;
    default: {
        constexpr std::string_view kDescription = "http://192.0.2.1/desc.xml";
        const HarbourFfiByteView url{reinterpret_cast<const std::uint8_t*>(kDescription.data()),
                                     kDescription.size()};
        (void)harbour_rs_upnp_control_url(input, url, &out.raw);
        harbour::ffi::ScopedFfiBytes runtime_url;
        (void)harbour_rs_upnp_wanip_v1_control_url(input, url, &runtime_url.raw);
        break;
    }
    }
    return 0;
}
