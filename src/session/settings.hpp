#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

enum class EncryptionPolicy : std::uint8_t {
    Disable = 0,
    Prefer = 1,
    Require = 2
};

struct SessionSettings {
    std::filesystem::path download_dir{"downloads"};
    std::filesystem::path state_dir{};
    std::uint16_t listen_port{51413};
    std::uint32_t max_connections_per_torrent{60};
    std::uint32_t max_global_connections{200};
    std::uint64_t download_limit_bps{0};
    std::uint64_t upload_limit_bps{0};
    std::size_t disk_cache_bytes{32ULL * 1024ULL * 1024ULL};
    EncryptionPolicy encryption{EncryptionPolicy::Prefer};
    bool enable_dht{true};
    bool enable_pex{true};
    bool enable_lsd{true};
    bool enable_port_mapping{true};
    double seed_ratio_limit{0.0};
    bool dark_theme{true};
};

[[nodiscard]] std::vector<std::byte> EncodeSettings(const SessionSettings& settings);
[[nodiscard]] Result<SessionSettings> DecodeSettings(std::span<const std::byte> data);

} // namespace harbour
