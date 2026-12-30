#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"
#include "harbour_ffi.h"

namespace harbour::ffi {

struct ScopedFfiBytes {
    HarbourFfiBytes raw{};

    ScopedFfiBytes() noexcept = default;
    explicit ScopedFfiBytes(HarbourFfiBytes b) noexcept : raw(b) {}
    ~ScopedFfiBytes() noexcept { harbour_rs_free_bytes(raw); }

    ScopedFfiBytes(const ScopedFfiBytes&) = delete;
    ScopedFfiBytes& operator=(const ScopedFfiBytes&) = delete;
    ScopedFfiBytes(ScopedFfiBytes&& other) noexcept : raw(other.raw) { other.raw = {}; }
    ScopedFfiBytes& operator=(ScopedFfiBytes&& other) noexcept {
        if (this != &other) {
            harbour_rs_free_bytes(raw);
            raw = other.raw;
            other.raw = {};
        }
        return *this;
    }

    [[nodiscard]] std::vector<std::byte> ToVector() const {
        std::vector<std::byte> out(raw.len);
        if (raw.len > 0 && raw.data != nullptr) {
            std::memcpy(out.data(), raw.data, raw.len);
        }
        return out;
    }

    [[nodiscard]] std::string ToString() const {
        if (raw.len == 0 || raw.data == nullptr) {
            return {};
        }
        return std::string(reinterpret_cast<const char*>(raw.data), raw.len);
    }
};

struct ScopedFfiLimbs {
    HarbourFfiLimbs raw{};

    ScopedFfiLimbs() noexcept = default;
    explicit ScopedFfiLimbs(HarbourFfiLimbs l) noexcept : raw(l) {}
    ~ScopedFfiLimbs() noexcept { harbour_rs_free_limbs(raw); }

    ScopedFfiLimbs(const ScopedFfiLimbs&) = delete;
    ScopedFfiLimbs& operator=(const ScopedFfiLimbs&) = delete;
    ScopedFfiLimbs(ScopedFfiLimbs&& other) noexcept : raw(other.raw) { other.raw = {}; }
    ScopedFfiLimbs& operator=(ScopedFfiLimbs&& other) noexcept {
        if (this != &other) {
            harbour_rs_free_limbs(raw);
            raw = other.raw;
            other.raw = {};
        }
        return *this;
    }

    [[nodiscard]] std::vector<std::uint32_t> ToVector() const {
        std::vector<std::uint32_t> out(raw.len);
        if (raw.len > 0 && raw.data != nullptr) {
            std::memcpy(out.data(), raw.data, raw.len * sizeof(std::uint32_t));
        }
        return out;
    }
};

struct ScopedBencodeResult {
    HarbourBencodeDecodeResult raw{};

    ScopedBencodeResult() noexcept = default;
    explicit ScopedBencodeResult(HarbourBencodeDecodeResult r) noexcept : raw(r) {}
    ~ScopedBencodeResult() noexcept { harbour_rs_free_bencode_result(raw); }

    ScopedBencodeResult(const ScopedBencodeResult&) = delete;
    ScopedBencodeResult& operator=(const ScopedBencodeResult&) = delete;
    ScopedBencodeResult(ScopedBencodeResult&& other) noexcept : raw(other.raw) { other.raw = {}; }
    ScopedBencodeResult& operator=(ScopedBencodeResult&& other) noexcept {
        if (this != &other) {
            harbour_rs_free_bencode_result(raw);
            raw = other.raw;
            other.raw = {};
        }
        return *this;
    }
};

[[nodiscard]] inline std::string FfiBytesToString(const HarbourFfiBytes& b) {
    if (b.len == 0 || b.data == nullptr) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(b.data), b.len);
}

[[nodiscard]] inline std::vector<std::byte> FfiBytesToVector(const HarbourFfiBytes& b) {
    std::vector<std::byte> out(b.len);
    if (b.len > 0 && b.data != nullptr) {
        std::memcpy(out.data(), b.data, b.len);
    }
    return out;
}

[[nodiscard]] inline std::vector<std::string> FfiBytesListToStrings(const HarbourFfiBytesList& l) {
    std::vector<std::string> out;
    out.reserve(l.len);
    for (std::size_t i = 0; i < l.len; ++i) {
        out.push_back(FfiBytesToString(l.items[i]));
    }
    return out;
}

[[nodiscard]] inline HarbourFfiByteView FfiByteView(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

[[nodiscard]] inline HarbourFfiByteView FfiByteView(std::string_view bytes) noexcept {
    return FfiByteView(std::as_bytes(std::span(bytes)));
}

template <typename Hash>
[[nodiscard]] std::vector<Hash> FfiFlatHashes(const HarbourFfiBytes& bytes) {
    std::vector<Hash> hashes(bytes.len / sizeof(Hash));
    if (!hashes.empty()) {
        std::memcpy(hashes.data(), bytes.data, hashes.size() * sizeof(Hash));
    }
    return hashes;
}

template <typename T, void (*FreeFn)(T)>
struct ScopedFfiHandle {
    T raw{};

    ScopedFfiHandle() noexcept = default;
    explicit ScopedFfiHandle(T value) noexcept : raw(value) {}
    ~ScopedFfiHandle() noexcept { FreeFn(raw); }

    ScopedFfiHandle(const ScopedFfiHandle&) = delete;
    ScopedFfiHandle& operator=(const ScopedFfiHandle&) = delete;
    ScopedFfiHandle(ScopedFfiHandle&& other) noexcept : raw(other.raw) { other.raw = {}; }
    ScopedFfiHandle& operator=(ScopedFfiHandle&& other) noexcept {
        if (this != &other) {
            FreeFn(raw);
            raw = other.raw;
            other.raw = {};
        }
        return *this;
    }
};

using ScopedBytesList = ScopedFfiHandle<HarbourFfiBytesList, harbour_rs_free_bytes_list>;
using ScopedSemVer = ScopedFfiHandle<HarbourSemVer, harbour_rs_free_semver>;
using ScopedGitHubReleaseInfo =
    ScopedFfiHandle<HarbourGitHubReleaseInfo, harbour_rs_free_github_release_info>;
using ScopedMarkdownBlockList =
    ScopedFfiHandle<HarbourMarkdownBlockList, harbour_rs_free_markdown_blocks>;
using ScopedEndpointList = ScopedFfiHandle<HarbourEndpointList, harbour_rs_free_endpoint_list>;
using ScopedKeyValue = ScopedFfiHandle<HarbourKeyValue, harbour_rs_free_key_value>;
using ScopedTorrentMeta = ScopedFfiHandle<HarbourTorrentMeta, harbour_rs_free_torrent_meta>;
using ScopedResumeData = ScopedFfiHandle<HarbourResumeData, harbour_rs_free_resume_data>;
using ScopedWireMessage = ScopedFfiHandle<HarbourWireMessage, harbour_rs_free_wire_message>;
using ScopedKrpcMessage = ScopedFfiHandle<HarbourKrpcMessage, harbour_rs_free_krpc_message>;
using ScopedParsedUrl = ScopedFfiHandle<HarbourParsedUrl, harbour_rs_free_parsed_url>;
using ScopedMagnetUri = ScopedFfiHandle<HarbourMagnetUri, harbour_rs_free_magnet_uri>;
using ScopedIpFilterData = ScopedFfiHandle<HarbourIpFilterData, harbour_rs_free_ip_filter>;
using ScopedRssFeed = ScopedFfiHandle<HarbourRssParsedFeed, harbour_rs_free_rss_feed>;
using ScopedTorznabFeed = ScopedFfiHandle<HarbourTorznabFeed, harbour_rs_free_torznab_feed>;
using ScopedTorznabCaps = ScopedFfiHandle<HarbourTorznabCaps, harbour_rs_free_torznab_caps>;

[[nodiscard]] inline ErrorCode MapFfiStatus(HarbourFfiStatus status) noexcept {
    switch (status) {
    case HARBOUR_FFI_INVALID_ARGUMENT:
        return ErrorCode::InvalidArgument;
    case HARBOUR_FFI_PARSE_ERROR:
        return ErrorCode::ParseError;
    case HARBOUR_FFI_OUT_OF_RANGE:
        return ErrorCode::OutOfRange;
    case HARBOUR_FFI_PROTOCOL_ERROR:
        return ErrorCode::ProtocolError;
    case HARBOUR_FFI_HASH_MISMATCH:
        return ErrorCode::HashMismatch;
    case HARBOUR_FFI_NETWORK_ERROR:
        return ErrorCode::NetworkError;
    case HARBOUR_FFI_NOT_FOUND:
        return ErrorCode::NotFound;
    case HARBOUR_FFI_PERMISSION_DENIED:
        return ErrorCode::PermissionDenied;
    case HARBOUR_FFI_INTERNAL_FAULT:
    case HARBOUR_FFI_OK:
    default:
        return ErrorCode::InternalFault;
    }
}

[[nodiscard]] inline std::unexpected<Error> MakeFfiError(
    HarbourFfiStatus status,
    const ScopedFfiBytes& err_bytes,
    std::source_location loc = std::source_location::current()
) {
    std::string msg = err_bytes.ToString();
    if (msg.empty()) {
        msg = "Rust FFI operation failed";
    }
    return MakeError(MapFfiStatus(status), std::move(msg), loc);
}

} // namespace harbour::ffi
