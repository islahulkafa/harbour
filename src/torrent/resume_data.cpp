#include "torrent/resume_data.hpp"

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
            packed[i / 8U] = static_cast<char>(static_cast<unsigned char>(packed[i / 8U]) | bit_mask);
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
    dict.emplace(
        "info_hash",
        BencodeValue{std::string(reinterpret_cast<const char*>(resume.info_hash.data()), 20U)}
    );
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
    dict.emplace("saved_time", BencodeValue{resume.saved_unix_time});

    BencodeList trs;
    trs.reserve(resume.trackers.size());
    for (const auto& t : resume.trackers) {
        trs.emplace_back(t);
    }
    dict.emplace("trackers", BencodeValue{std::move(trs)});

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
        out.uploaded_bytes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
    }
    if (const auto it = dict->find("downloaded"); it != dict->end() && it->second.IsInt()) {
        out.downloaded_bytes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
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
    if (const auto it = dict->find("trackers"); it != dict->end() && it->second.IsList()) {
        for (const auto& elem : *it->second.AsList()) {
            if (const auto* s = elem.AsBytes()) {
                out.trackers.push_back(*s);
            }
        }
    }

    return out;
}

} // namespace harbour
