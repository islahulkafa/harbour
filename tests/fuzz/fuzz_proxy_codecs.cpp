#include <cstddef>
#include <cstdint>

#include "core/rust_ffi.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    const HarbourFfiByteView input{data + 1U, size - 1U};
    harbour::ffi::ScopedFfiBytes error;
    std::uint8_t method = 0;
    std::size_t consumed = 0;
    HarbourSocks5Packet packet{};

    // Use the pure entry points so mutated domains never reach the OS resolver.
    switch (data[0] % 6U) {
    case 0:
        (void)harbour_rs_socks5_method_parse(input, &method, &consumed, &error.raw);
        break;
    case 1:
        (void)harbour_rs_socks5_auth_parse(input, &consumed, &error.raw);
        break;
    case 2:
        (void)harbour_rs_socks5_connect_parse(input, &consumed, &error.raw);
        break;
    case 3:
        (void)harbour_rs_socks5_udp_associate_parse(input, &packet, &error.raw);
        break;
    case 4:
        (void)harbour_rs_socks5_udp_datagram_parse(input, &packet, &error.raw);
        break;
    default:
        (void)harbour_rs_http_connect_parse(input, &consumed, &error.raw);
        break;
    }
    return 0;
}
