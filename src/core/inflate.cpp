#include "core/inflate.hpp"

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

using InflateFn = HarbourFfiStatus (*)(const uint8_t*, size_t, size_t, HarbourFfiBytes*,
                                       HarbourFfiBytes*);

[[nodiscard]] Result<std::vector<std::byte>> RunInflate(InflateFn fn,
                                                        std::span<const std::byte> input,
                                                        std::size_t max_output_bytes) {
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        input.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(input.data());
    const auto status = fn(ptr, input.size(), max_output_bytes, &out.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    return out.ToVector();
}

} // namespace

Result<std::vector<std::byte>> InflateRaw(std::span<const std::byte> input,
                                          std::size_t max_output_bytes) {
    return RunInflate(&harbour_rs_inflate_raw, input, max_output_bytes);
}

Result<std::vector<std::byte>> InflateZlib(std::span<const std::byte> input,
                                           std::size_t max_output_bytes) {
    return RunInflate(&harbour_rs_inflate_zlib, input, max_output_bytes);
}

Result<std::vector<std::byte>> InflateGzip(std::span<const std::byte> input,
                                           std::size_t max_output_bytes) {
    return RunInflate(&harbour_rs_inflate_gzip, input, max_output_bytes);
}

} // namespace harbour
