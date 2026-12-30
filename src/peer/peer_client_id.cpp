#include "peer/peer_client_id.hpp"

#include "core/rust_ffi.hpp"

namespace harbour {

std::string DecodePeerClientName(std::span<const std::byte, 20> peer_id,
                                 std::string_view ext_client_version) {
    ffi::ScopedFfiBytes out;
    const auto status = harbour_rs_peer_decode_client_name(
        ffi::FfiByteView(peer_id).data, ffi::FfiByteView(ext_client_version), &out.raw);
    return status == HARBOUR_FFI_OK ? out.ToString() : "Unknown";
}

} // namespace harbour
