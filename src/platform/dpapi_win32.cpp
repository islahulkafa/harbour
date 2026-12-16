#include "platform/dpapi.hpp"

#include <cstring>
#include <format>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <dpapi.h>
#endif

namespace harbour {

namespace {

inline constexpr std::size_t kMaxSecretBytes = 8192U;

#ifdef _WIN32
struct LocalFreeGuard {
    BYTE* ptr{nullptr};
    DWORD len{0};
    bool wipe{false};

    LocalFreeGuard() noexcept = default;
    LocalFreeGuard(BYTE* p, DWORD l, bool w) noexcept : ptr(p), len(l), wipe(w) {}
    LocalFreeGuard(const LocalFreeGuard&) = delete;
    LocalFreeGuard& operator=(const LocalFreeGuard&) = delete;
    LocalFreeGuard(LocalFreeGuard&&) = delete;
    LocalFreeGuard& operator=(LocalFreeGuard&&) = delete;

    ~LocalFreeGuard() noexcept {
        if (ptr != nullptr) {
            if (wipe && len > 0U) {
                SecureZeroMemory(ptr, len);
            }
            LocalFree(ptr);
        }
    }
};
#endif

} // namespace

Result<std::vector<std::byte>> ProtectUserSecret(std::string_view plaintext,
                                                 std::string_view purpose) {
    if (plaintext.size() > kMaxSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Secret exceeds maximum supported size");
    }
    if (plaintext.empty()) {
        return std::vector<std::byte>{};
    }

#ifdef _WIN32
    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(plaintext.size());
    in_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));

    DATA_BLOB entropy_blob{};
    entropy_blob.cbData = static_cast<DWORD>(purpose.size());
    entropy_blob.pbData =
        purpose.empty() ? nullptr : reinterpret_cast<BYTE*>(const_cast<char*>(purpose.data()));

    DATA_BLOB out_blob{};
    if (CryptProtectData(&in_blob, nullptr, purpose.empty() ? nullptr : &entropy_blob, nullptr,
                         nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob) == FALSE) {
        return MakeError(ErrorCode::InternalFault,
                         std::format("CryptProtectData failed (Win32 {})", GetLastError()));
    }
    const LocalFreeGuard out_guard(out_blob.pbData, out_blob.cbData, false);

    std::vector<std::byte> out(out_blob.cbData);
    if (out_blob.cbData > 0U) {
        std::memcpy(out.data(), out_blob.pbData, out_blob.cbData);
    }
    return out;
#else
    (void)purpose;
    return MakeError(ErrorCode::InternalFault, "DPAPI is only supported on Windows");
#endif
}

Result<std::string> UnprotectUserSecret(std::span<const std::byte> ciphertext,
                                        std::string_view purpose) {
    if (ciphertext.size() > kMaxSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Encrypted secret exceeds maximum supported size");
    }
    if (ciphertext.empty()) {
        return std::string{};
    }

#ifdef _WIN32
    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(ciphertext.size());
    in_blob.pbData = reinterpret_cast<BYTE*>(const_cast<std::byte*>(ciphertext.data()));

    DATA_BLOB entropy_blob{};
    entropy_blob.cbData = static_cast<DWORD>(purpose.size());
    entropy_blob.pbData =
        purpose.empty() ? nullptr : reinterpret_cast<BYTE*>(const_cast<char*>(purpose.data()));

    DATA_BLOB out_blob{};
    if (CryptUnprotectData(&in_blob, nullptr, purpose.empty() ? nullptr : &entropy_blob, nullptr,
                           nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out_blob) == FALSE) {
        return MakeError(ErrorCode::PermissionDenied,
                         std::format("CryptUnprotectData failed (Win32 {})", GetLastError()));
    }
    const LocalFreeGuard out_guard(out_blob.pbData, out_blob.cbData, true);

    if (out_blob.cbData > kMaxSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Decrypted secret exceeds maximum supported size");
    }
    std::string out(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
    return out;
#else
    (void)purpose;
    return MakeError(ErrorCode::InternalFault, "DPAPI is only supported on Windows");
#endif
}

} // namespace harbour
