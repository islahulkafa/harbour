#include "tracker/url.hpp"

#include "core/rust_ffi.hpp"

namespace harbour {

Result<ParsedUrl> ParseUrl(std::string_view url) {
    ffi::ScopedParsedUrl parsed;
    ffi::ScopedFfiBytes err;
    const auto* ptr = url.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(url.data());
    const auto status = harbour_rs_url_parse(ptr, url.size(), &parsed.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    return ParsedUrl{
        .scheme = ffi::FfiBytesToString(parsed.raw.scheme),
        .host = ffi::FfiBytesToString(parsed.raw.host),
        .port = parsed.raw.port,
        .path_and_query = ffi::FfiBytesToString(parsed.raw.path_and_query),
    };
}

std::string ResolveUrlReference(std::string_view base, std::string_view reference) {
    ffi::ScopedFfiBytes out;
    const auto* b = base.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(base.data());
    const auto* r =
        reference.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(reference.data());
    if (harbour_rs_url_resolve(b, base.size(), r, reference.size(), &out.raw) != HARBOUR_FFI_OK) {
        return std::string(reference);
    }
    return out.ToString();
}

std::string PercentEncodeBytes(std::span<const std::byte> bytes) {
    ffi::ScopedFfiBytes out;
    const auto* ptr =
        bytes.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(bytes.data());
    if (harbour_rs_url_percent_encode(ptr, bytes.size(), &out.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToString();
}

std::string PercentEncodeString(std::string_view text) {
    return PercentEncodeBytes(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

} // namespace harbour
