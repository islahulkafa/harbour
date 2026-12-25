#include "torrent/resume_data.hpp"

#include <charconv>
#include <cstring>

#include "bencode/bencode.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string PackPieces(const std::vector<bool>& bits) {
    const std::size_t byte_len = (bits.size() + 7U) / 8U;
    std::string packed(byte_len, '\0');
    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (bits[i]) {
            const auto bit_mask = static_cast<unsigned char>(1U << (7U - (i % 8U)));
            packed[i / 8U] =
                static_cast<char>(static_cast<unsigned char>(packed[i / 8U]) | bit_mask);
        }
    }
    return packed;
}

[[nodiscard]] std::vector<bool> UnpackPieces(std::string_view packed, std::size_t piece_count) {
    std::vector<bool> bits(piece_count, false);
    for (std::size_t i = 0; i < piece_count; ++i) {
        const std::size_t byte_idx = i / 8U;
        if (byte_idx >= packed.size()) {
            break;
        }
        const auto byte_val = static_cast<unsigned char>(packed[byte_idx]);
        bits[i] = (byte_val & static_cast<unsigned char>(1U << (7U - (i % 8U)))) != 0U;
    }
    return bits;
}

} // namespace

std::vector<std::byte> EncodeResumeData(const ResumeData& resume) {
    BencodeDict dict;
    dict.emplace("info_hash", BencodeValue{std::string(
                                  reinterpret_cast<const char*>(resume.info_hash.data()), 20U)});
    dict.emplace("name", BencodeValue{resume.name});
    dict.emplace("save_path", BencodeValue{resume.save_path});
    dict.emplace("piece_count", BencodeValue{static_cast<std::int64_t>(resume.have_pieces.size())});
    dict.emplace("pieces", BencodeValue{PackPieces(resume.have_pieces)});

    BencodeList prios;
    prios.reserve(resume.file_priorities.size());
    for (FilePriority p : resume.file_priorities) {
        prios.emplace_back(static_cast<std::int64_t>(p));
    }
    dict.emplace("file_priorities", BencodeValue{std::move(prios)});

    dict.emplace("uploaded", BencodeValue{static_cast<std::int64_t>(resume.uploaded_bytes)});
    dict.emplace("downloaded", BencodeValue{static_cast<std::int64_t>(resume.downloaded_bytes)});
    dict.emplace("paused", BencodeValue{std::int64_t{resume.paused ? 1 : 0}});
    dict.emplace("sequential", BencodeValue{std::int64_t{resume.sequential ? 1 : 0}});
    if (resume.added_unix_time > 0) {
        dict.emplace("added_unix_time", BencodeValue{resume.added_unix_time});
    }
    if (resume.completed_unix_time > 0) {
        dict.emplace("completed_unix_time", BencodeValue{resume.completed_unix_time});
    }
    dict.emplace("saved_time", BencodeValue{resume.saved_unix_time});

    BencodeList trs;
    trs.reserve(resume.trackers.size());
    for (const auto& t : resume.trackers) {
        trs.emplace_back(t);
    }
    dict.emplace("trackers", BencodeValue{std::move(trs)});
    dict.emplace("category", BencodeValue{resume.category});
    BencodeList tag_list;
    tag_list.reserve(resume.tags.size());
    for (const auto& t : resume.tags) {
        if (!t.empty()) {
            tag_list.emplace_back(t);
        }
    }
    dict.emplace("tags", BencodeValue{std::move(tag_list)});
    dict.emplace("queue_pos", BencodeValue{static_cast<std::int64_t>(resume.queue_position)});
    dict.emplace("seeding_sec", BencodeValue{static_cast<std::int64_t>(resume.seeding_seconds)});
    dict.emplace("dl_limit", BencodeValue{static_cast<std::int64_t>(resume.download_limit_bps)});
    dict.emplace("ul_limit", BencodeValue{static_cast<std::int64_t>(resume.upload_limit_bps)});
    BencodeList ws_list;
    for (const auto& ws : resume.web_seeds) {
        if (!ws.empty()) {
            ws_list.emplace_back(ws);
        }
    }
    dict.emplace("web_seeds", BencodeValue{std::move(ws_list)});
    dict.emplace(
        "seed_ratio_ovr_milli",
        BencodeValue{static_cast<std::int64_t>(
            resume.seed_ratio_override < 0.0 ? -1000.0 : resume.seed_ratio_override * 1000.0)});
    if (resume.completion_pending) {
        dict.emplace("completion_pending", BencodeValue{std::int64_t{1}});
    }
    dict.emplace("completion_mode", BencodeValue{std::int64_t{resume.completion_mode_override}});
    dict.emplace("seed_time_ovr_min",
                 BencodeValue{static_cast<std::int64_t>(resume.seed_time_override_minutes)});
    dict.emplace("final_save_path", BencodeValue{resume.final_save_path});
    dict.emplace("uses_inc_ext", BencodeValue{std::int64_t{resume.uses_incomplete_ext ? 1 : 0}});
    if (resume.first_last_piece_priority) {
        dict.emplace("first_last_priority", BencodeValue{std::int64_t{1}});
    }
    if (resume.super_seeding) {
        dict.emplace("super_seeding", BencodeValue{std::int64_t{1}});
    }
    if (resume.auto_tmm) {
        dict.emplace("auto_tmm", BencodeValue{std::int64_t{1}});
    }
    if (!resume.file_path_overrides.empty()) {
        BencodeDict renames;
        for (const auto& [idx, path] : resume.file_path_overrides) {
            if (!path.empty()) {
                renames.emplace(std::to_string(idx), BencodeValue{path});
            }
        }
        if (!renames.empty()) {
            dict.emplace("file_renames", BencodeValue{std::move(renames)});
        }
    }
    if (resume.info_hash_v2.has_value()) {
        dict.emplace("info_hash_v2",
                     BencodeValue{std::string(
                         reinterpret_cast<const char*>(resume.info_hash_v2->data()), 32U)});
    }
    if (!resume.piece_layers.empty()) {
        BencodeDict pl;
        for (const auto& [root, hashes] : resume.piece_layers) {
            std::string raw;
            raw.reserve(hashes.size() * 32U);
            for (const auto& h : hashes) {
                raw.append(reinterpret_cast<const char*>(h.data()), 32U);
            }
            pl.emplace(std::string(reinterpret_cast<const char*>(root.data()), 32U),
                       BencodeValue{std::move(raw)});
        }
        dict.emplace("piece_layers", BencodeValue{std::move(pl)});
    }

    return EncodeBencode(BencodeValue{std::move(dict)});
}

Result<ResumeData> DecodeResumeData(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "Resume data must be a Bencode dictionary");
    }

    ResumeData out;
    const auto hash_it = dict->find("info_hash");
    if (hash_it == dict->end() || !hash_it->second.IsBytes() ||
        hash_it->second.AsBytes()->size() != 20U) {
        return MakeError(ErrorCode::ParseError, "Resume data missing valid 20-byte info_hash");
    }
    std::memcpy(out.info_hash.data(), hash_it->second.AsBytes()->data(), 20U);

    if (const auto it = dict->find("name"); it != dict->end() && it->second.IsBytes()) {
        out.name = *it->second.AsBytes();
    }
    if (const auto it = dict->find("save_path"); it != dict->end() && it->second.IsBytes()) {
        out.save_path = *it->second.AsBytes();
    }

    std::size_t piece_count = 0;
    if (const auto it = dict->find("piece_count"); it != dict->end() && it->second.IsInt()) {
        const std::int64_t pc = *it->second.AsInt();
        if (pc < 0) {
            return MakeError(ErrorCode::ParseError, "Negative piece_count in resume data");
        }
        piece_count = static_cast<std::size_t>(pc);
    }
    if (const auto it = dict->find("pieces"); it != dict->end() && it->second.IsBytes()) {
        out.have_pieces = UnpackPieces(*it->second.AsBytes(), piece_count);
    }

    if (const auto it = dict->find("file_priorities"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* val = elem.AsInt()) {
                out.file_priorities.push_back(static_cast<FilePriority>(*val));
            }
        }
    }

    if (const auto it = dict->find("uploaded"); it != dict->end() && it->second.IsInt()) {
        out.uploaded_bytes =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("downloaded"); it != dict->end() && it->second.IsInt()) {
        out.downloaded_bytes =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("paused"); it != dict->end() && it->second.IsInt()) {
        out.paused = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("sequential"); it != dict->end() && it->second.IsInt()) {
        out.sequential = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("saved_time"); it != dict->end() && it->second.IsInt()) {
        out.saved_unix_time = *it->second.AsInt();
    }
    if (const auto it = dict->find("added_unix_time"); it != dict->end() && it->second.IsInt()) {
        out.added_unix_time = std::max<std::int64_t>(0, *it->second.AsInt());
    }
    if (const auto it = dict->find("completed_unix_time");
        it != dict->end() && it->second.IsInt()) {
        out.completed_unix_time = std::max<std::int64_t>(0, *it->second.AsInt());
    }
    if (const auto it = dict->find("trackers"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* s = elem.AsBytes()) {
                out.trackers.push_back(*s);
            }
        }
    }
    if (const auto it = dict->find("category"); it != dict->end() && it->second.IsBytes()) {
        out.category = *it->second.AsBytes();
    }
    if (const auto it = dict->find("tags"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* s = elem.AsBytes(); s != nullptr && !s->empty()) {
                out.tags.push_back(*s);
            }
        }
    }
    if (const auto it = dict->find("queue_pos"); it != dict->end() && it->second.IsInt()) {
        out.queue_position =
            static_cast<std::uint32_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("seeding_sec"); it != dict->end() && it->second.IsInt()) {
        out.seeding_seconds =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("dl_limit"); it != dict->end() && it->second.IsInt()) {
        out.download_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("ul_limit"); it != dict->end() && it->second.IsInt()) {
        out.upload_limit_bps =
            static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("web_seeds"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* s = elem.AsBytes(); s != nullptr && !s->empty()) {
                out.web_seeds.push_back(*s);
            }
        }
    }
    if (const auto it = dict->find("seed_ratio_ovr_milli");
        it != dict->end() && it->second.IsInt()) {
        const std::int64_t milli = *it->second.AsInt();
        out.seed_ratio_override = milli < 0 ? -1.0 : static_cast<double>(milli) / 1000.0;
    }
    if (const auto it = dict->find("seed_time_ovr_min"); it != dict->end() && it->second.IsInt()) {
        out.seed_time_override_minutes = static_cast<std::int32_t>(*it->second.AsInt());
    }
    if (const auto it = dict->find("final_save_path"); it != dict->end() && it->second.IsBytes()) {
        out.final_save_path = *it->second.AsBytes();
    }
    if (const auto it = dict->find("uses_inc_ext"); it != dict->end() && it->second.IsInt()) {
        out.uses_incomplete_ext = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("first_last_priority");
        it != dict->end() && it->second.IsInt()) {
        out.first_last_piece_priority = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("super_seeding"); it != dict->end() && it->second.IsInt()) {
        out.super_seeding = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("auto_tmm"); it != dict->end() && it->second.IsInt()) {
        out.auto_tmm = (*it->second.AsInt() != 0);
    }
    if (const auto it = dict->find("file_renames"); it != dict->end() && it->second.IsDict()) {
        for (const auto& [k, v] : *it->second.AsDict()) {
            if (!v.IsBytes() || v.AsBytes()->empty()) {
                continue;
            }
            std::size_t idx = 0;
            const auto [ptr, ec] = std::from_chars(k.data(), k.data() + k.size(), idx);
            if (ec == std::errc{} && ptr == k.data() + k.size()) {
                out.file_path_overrides.emplace(idx, *v.AsBytes());
            }
        }
    }
    if (const auto it = dict->find("info_hash_v2");
        it != dict->end() && it->second.IsBytes() && it->second.AsBytes()->size() == 32U) {
        Sha256Hash v2{};
        std::memcpy(v2.data(), it->second.AsBytes()->data(), 32U);
        out.info_hash_v2 = v2;
    }
    if (const auto it = dict->find("piece_layers"); it != dict->end() && it->second.IsDict()) {
        for (const auto& [k, v] : *it->second.AsDict()) {
            if (k.size() != 32U || !v.IsBytes() || (v.AsBytes()->size() % 32U) != 0U) {
                continue;
            }
            Sha256Hash root{};
            std::memcpy(root.data(), k.data(), 32U);
            const std::size_t n = v.AsBytes()->size() / 32U;
            std::vector<Sha256Hash> layer(n);
            for (std::size_t i = 0; i < n; ++i) {
                std::memcpy(layer[i].data(), v.AsBytes()->data() + i * 32U, 32U);
            }
            out.piece_layers.emplace(root, std::move(layer));
        }
    }

    if (const auto it = dict->find("completion_pending"); it != dict->end() && it->second.IsInt()) {
        out.completion_pending = *it->second.AsInt() == 1;
    }
    if (const auto it = dict->find("completion_mode"); it != dict->end() && it->second.IsInt()) {
        const auto value = *it->second.AsInt();
        if (value >= 0 && value <= 2) {
            out.completion_mode_override = static_cast<std::uint8_t>(value);
        }
    }
    return out;
}

} // namespace harbour
