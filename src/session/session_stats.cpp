#include "session/session_stats.hpp"

#include <algorithm>

#include "bencode/bencode.hpp"

namespace harbour {

std::vector<std::byte> EncodeLifetimeStats(const LifetimeStats& stats) {
    BencodeDict dict;
    dict.emplace("all_time_dl",
                 BencodeValue{static_cast<std::int64_t>(stats.all_time_downloaded_bytes)});
    dict.emplace("all_time_ul",
                 BencodeValue{static_cast<std::int64_t>(stats.all_time_uploaded_bytes)});
    dict.emplace("all_time_waste",
                 BencodeValue{static_cast<std::int64_t>(stats.all_time_wasted_bytes)});
    dict.emplace("all_time_hf_bytes",
                 BencodeValue{static_cast<std::int64_t>(stats.all_time_hashfail_bytes)});
    dict.emplace("all_time_hf_count",
                 BencodeValue{static_cast<std::int64_t>(stats.all_time_hashfail_count)});
    dict.emplace("session_count", BencodeValue{static_cast<std::int64_t>(stats.session_count)});
    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<LifetimeStats> DecodeLifetimeStats(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Stats file is not a Bencode dictionary");
    }

    auto read_u64 = [dict](std::string_view key) -> std::uint64_t {
        if (const auto it = dict->find(key); it != dict->end() && it->second.IsInt()) {
            return static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
        }
        return 0ULL;
    };

    LifetimeStats s;
    s.all_time_downloaded_bytes = read_u64("all_time_dl");
    s.all_time_uploaded_bytes = read_u64("all_time_ul");
    s.all_time_wasted_bytes = read_u64("all_time_waste");
    s.all_time_hashfail_bytes = read_u64("all_time_hf_bytes");
    s.all_time_hashfail_count = read_u64("all_time_hf_count");
    s.session_count = read_u64("session_count");
    return s;
}

} // namespace harbour
