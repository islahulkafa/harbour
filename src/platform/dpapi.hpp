#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

/// Encrypts a UTF-8 secret using Windows DPAPI scoped to the current user and purpose entropy.
[[nodiscard]] Result<std::vector<std::byte>> ProtectUserSecret(std::string_view plaintext,
                                                               std::string_view purpose);

/// Decrypts a DPAPI-protected secret previously created with ProtectUserSecret and the same
/// purpose.
[[nodiscard]] Result<std::string> UnprotectUserSecret(std::span<const std::byte> ciphertext,
                                                      std::string_view purpose);

} // namespace harbour
