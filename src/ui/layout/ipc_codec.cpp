#include "ui/layout/ipc_codec.hpp"

#include <cstdint>

#include "core/rust_ffi.hpp"

namespace harbour {

std::string EncodeIpcArgs(std::span<const std::string> args) {
    constexpr auto header_bytes = sizeof(std::uint32_t);
    constexpr auto max_args = (kMaxIpcPayloadBytes - header_bytes) / header_bytes;
    args = args.first(args.size() < max_args ? args.size() : max_args);
    std::vector<HarbourFfiByteView> views;
    views.reserve(args.size());
    for (const auto& arg : args) {
        views.push_back(ffi::FfiByteView(arg));
    }

    ffi::ScopedFfiBytes out;
    const auto status =
        harbour_rs_ipc_encode_args(views.data(), views.size(), kMaxIpcPayloadBytes, &out.raw);
    return status == HARBOUR_FFI_OK ? out.ToString() : std::string{};
}

std::vector<std::string> DecodeIpcArgs(std::string_view payload) {
    ffi::ScopedBytesList out;
    const auto status =
        harbour_rs_ipc_decode_args(ffi::FfiByteView(payload), kMaxIpcPayloadBytes, &out.raw);
    return status == HARBOUR_FFI_OK ? ffi::FfiBytesListToStrings(out.raw)
                                    : std::vector<std::string>{};
}

} // namespace harbour
