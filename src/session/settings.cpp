#include "session/settings.hpp"

#include <algorithm>

#include "bencode/bencode.hpp"

namespace harbour {

std::vector<std::byte> EncodeSettings(const SessionSettings& settings) {
    BencodeDict dict;
    dict.emplace("download_dir", BencodeValue{settings.download_dir.string()});
    dict.emplace("state_dir", BencodeValue{settings.state_dir.string()});
    dict.emplace("listen_port", BencodeValue{static_cast<std::int64_t>(settings.listen_port)});
    dict.emplace("max_conns_torrent", BencodeValue{static_cast<std::int64_t>(settings.max_connections_per_torrent)});
    dict.emplace("max_conns_global", BencodeValue{static_cast<std::int64_t>(settings.max_global_connections)});
    dict.emplace("dl_limit", BencodeValue{static_cast<std::int64_t>(settings.download_limit_bps)});
    dict.emplace("ul_limit", BencodeValue{static_cast<std::int64_t>(settings.upload_limit_bps)});
    dict.emplace("cache_bytes", BencodeValue{static_cast<std::int64_t>(settings.disk_cache_bytes)});
    dict.emplace("encryption", BencodeValue{static_cast<std::int64_t>(settings.encryption)});
    dict.emplace("enable_dht", BencodeValue{std::int64_t{settings.enable_dht ? 1 : 0}});
    dict.emplace("enable_pex", BencodeValue{std::int64_t{settings.enable_pex ? 1 : 0}});
    dict.emplace("enable_lsd", BencodeValue{std::int64_t{settings.enable_lsd ? 1 : 0}});
    dict.emplace("enable_port_mapping", BencodeValue{std::int64_t{settings.enable_port_mapping ? 1 : 0}});
    dict.emplace(
        "seed_ratio_milli",
        BencodeValue{static_cast<std::int64_t>(settings.seed_ratio_limit * 1000.0)}
    );
    dict.emplace("dark_theme", BencodeValue{std::int64_t{settings.dark_theme ? 1 : 0}});
    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<SessionSettings> DecodeSettings(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Settings file is not a Bencode dictionary");
    }

    SessionSettings s;
    if (const auto it = dict->find("download_dir"); it != dict->end() && it->second.IsBytes()) {
        s.download_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("state_dir"); it != dict->end() && it->second.IsBytes()) {
        s.state_dir = *it->second.AsBytes();
    }
    if (const auto it = dict->find("listen_port"); it != dict->end() && it->second.IsInt()) {
        s.listen_port = static_cast<std::uint16_t>(std::clamp<std::int64_t>(*it->second.AsInt(), 0, 65535));
    }
    if (const auto it = dict->find("max_conns_torrent"); it != dict->end() && it->second.IsInt()) {
        s.max_connections_per_torrent = static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("max_conns_global"); it != dict->end() && it->second.IsInt()) {
        s.max_global_connections = static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
    }
    if (const auto it = dict->find("dl_limit"); it != dict->end() && it->second.IsInt()) {
        s.download_limit_bps = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("ul_limit"); it != dict->end() && it->second.IsInt()) {
        s.upload_limit_bps = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("cache_bytes"); it != dict->end() && it->second.IsInt()) {
        s.disk_cache_bytes = static_cast<std::size_t>(std::max<std::int64_t>(1048576, *it->second.AsInt()));
    }
    if (const auto it = dict->find("encryption"); it != dict->end() && it->second.IsInt()) {
        const auto raw = std::clamp<std::int64_t>(*it->second.AsInt(), 0, 2);
        s.encryption = static_cast<EncryptionPolicy>(raw);
    }
    if (const auto it = dict->find("enable_dht"); it != dict->end() && it->second.IsInt()) {
        s.enable_dht = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_pex"); it != dict->end() && it->second.IsInt()) {
        s.enable_pex = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_lsd"); it != dict->end() && it->second.IsInt()) {
        s.enable_lsd = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("enable_port_mapping"); it != dict->end() && it->second.IsInt()) {
        s.enable_port_mapping = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("seed_ratio_milli"); it != dict->end() && it->second.IsInt()) {
        s.seed_ratio_limit = static_cast<double>(std::max<std::int64_t>(0, *it->second.AsInt())) / 1000.0;
    }
    if (const auto it = dict->find("dark_theme"); it != dict->end() && it->second.IsInt()) {
        s.dark_theme = (*it->second.AsInt() != 0);
    }
    return s;
}

} // namespace harbour
