#include "crypto/random.hpp"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <fstream>
#endif

namespace harbour {

Result<void> FillRandomBytes(std::span<std::byte> out) {
    if (out.empty()) {
        return {};
    }

#ifdef _WIN32
    const NTSTATUS status = BCryptGenRandom(
        nullptr,
        reinterpret_cast<PUCHAR>(out.data()),
        static_cast<ULONG>(out.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG
    );
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptGenRandom failed");
    }
    return {};
#else
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (!urandom) {
        return MakeError(ErrorCode::IoError, "Failed to open /dev/urandom");
    }
    urandom.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!urandom) {
        return MakeError(ErrorCode::IoError, "Failed to read entropy from /dev/urandom");
    }
    return {};
#endif
}

} // namespace harbour
