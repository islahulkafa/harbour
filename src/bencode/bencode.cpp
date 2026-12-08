#include "bencode/bencode.hpp"

#include <charconv>
#include <format>
#include <optional>
#include <string_view>

namespace harbour {

namespace {

class Decoder {
public:
    Decoder(std::span<const std::byte> data, std::size_t max_depth) noexcept
        : bytes_(data), max_depth_(max_depth) {}

    [[nodiscard]] Result<BencodeValue> ParseRoot(bool track_top_info = false) {
        return ParseValue(0, track_top_info);
    }

    [[nodiscard]] std::size_t Offset() const noexcept { return pos_; }
    [[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> RawInfoRange() const noexcept {
        return raw_info_range_;
    }

private:
    [[nodiscard]] char Peek() const noexcept {
        return static_cast<char>(std::to_integer<unsigned char>(bytes_[pos_]));
    }

    [[nodiscard]] Result<BencodeValue> ParseValue(std::size_t depth, bool track_top_info) {
        if (depth > max_depth_) {
            return MakeError(ErrorCode::ParseError, "Bencode nesting depth exceeds maximum");
        }
        if (pos_ >= bytes_.size()) {
            return MakeError(ErrorCode::ParseError, "Unexpected end of Bencode input");
        }

        const char ch = Peek();
        if (ch == 'i') {
            return ParseInt();
        }
        if (ch == 'l') {
            return ParseList(depth);
        }
        if (ch == 'd') {
            return ParseDict(depth, track_top_info);
        }
        if (ch >= '0' && ch <= '9') {
            auto str = ParseByteString();
            if (!str) {
                return std::unexpected(str.error());
            }
            return BencodeValue{std::move(*str)};
        }
        return MakeError(ErrorCode::ParseError, "Invalid Bencode type prefix");
    }

    [[nodiscard]] Result<BencodeValue> ParseInt() {
        ++pos_; // consume 'i'
        const std::size_t start = pos_;
        while (pos_ < bytes_.size() && Peek() != 'e') {
            ++pos_;
        }
        if (pos_ >= bytes_.size()) {
            return MakeError(ErrorCode::ParseError, "Unterminated Bencode integer");
        }
        const std::size_t end = pos_;
        ++pos_; // consume 'e'

        if (start == end) {
            return MakeError(ErrorCode::ParseError, "Empty Bencode integer");
        }

        const auto sv = SliceStringView(start, end);
        if (sv == "-0") {
            return MakeError(ErrorCode::ParseError, "Negative zero is invalid in Bencode");
        }
        if (sv.size() > 1 && sv[0] == '0') {
            return MakeError(ErrorCode::ParseError, "Leading zero in Bencode integer");
        }
        if (sv.size() > 2 && sv[0] == '-' && sv[1] == '0') {
            return MakeError(ErrorCode::ParseError, "Leading zero in negative Bencode integer");
        }

        std::int64_t val = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
        if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
            return MakeError(ErrorCode::ParseError, "Invalid or out-of-range Bencode integer");
        }
        return BencodeValue{val};
    }

    [[nodiscard]] Result<std::string> ParseByteString() {
        const std::size_t len_start = pos_;
        while (pos_ < bytes_.size() && Peek() != ':') {
            const char c = Peek();
            if (c < '0' || c > '9') {
                return MakeError(ErrorCode::ParseError, "Non-digit in Bencode string length");
            }
            ++pos_;
        }
        if (pos_ >= bytes_.size()) {
            return MakeError(ErrorCode::ParseError, "Missing ':' in Bencode byte string");
        }
        const std::size_t len_end = pos_;
        ++pos_; // consume ':'

        const auto len_sv = SliceStringView(len_start, len_end);
        if (len_sv.empty() || (len_sv.size() > 1 && len_sv[0] == '0')) {
            return MakeError(ErrorCode::ParseError, "Invalid Bencode string length prefix");
        }

        std::size_t byte_len = 0;
        const auto [ptr, ec] = std::from_chars(len_sv.data(), len_sv.data() + len_sv.size(), byte_len);
        if (ec != std::errc{} || ptr != len_sv.data() + len_sv.size()) {
            return MakeError(ErrorCode::ParseError, "Bencode string length overflow");
        }

        if (byte_len > bytes_.size() - pos_) {
            return MakeError(ErrorCode::ParseError, "Truncated Bencode byte string");
        }

        const auto str_sv = SliceStringView(pos_, pos_ + byte_len);
        pos_ += byte_len;
        return std::string(str_sv);
    }

    [[nodiscard]] Result<BencodeValue> ParseList(std::size_t depth) {
        ++pos_; // consume 'l'
        BencodeList list;
        while (pos_ < bytes_.size() && Peek() != 'e') {
            auto item = ParseValue(depth + 1U, false);
            if (!item) {
                return std::unexpected(item.error());
            }
            list.push_back(std::move(*item));
        }
        if (pos_ >= bytes_.size()) {
            return MakeError(ErrorCode::ParseError, "Unterminated Bencode list");
        }
        ++pos_; // consume 'e'
        return BencodeValue{std::move(list)};
    }

    [[nodiscard]] Result<BencodeValue> ParseDict(std::size_t depth, bool track_top_info) {
        ++pos_; // consume 'd'
        BencodeDict dict;
        while (pos_ < bytes_.size() && Peek() != 'e') {
            if (Peek() < '0' || Peek() > '9') {
                return MakeError(ErrorCode::ParseError, "Bencode dictionary key must be a byte string");
            }
            auto key = ParseByteString();
            if (!key) {
                return std::unexpected(key.error());
            }

            const bool is_top_info = track_top_info && depth == 0 && *key == "info";
            const std::size_t val_start = pos_;
            auto val = ParseValue(depth + 1U, false);
            if (!val) {
                return std::unexpected(val.error());
            }
            if (is_top_info) {
                if (!val->IsDict()) {
                    return MakeError(ErrorCode::ParseError, "Torrent 'info' field must be a dictionary");
                }
                raw_info_range_ = std::pair<std::size_t, std::size_t>{val_start, pos_};
            }
            dict.insert_or_assign(std::move(*key), std::move(*val));
        }
        if (pos_ >= bytes_.size()) {
            return MakeError(ErrorCode::ParseError, "Unterminated Bencode dictionary");
        }
        ++pos_; // consume 'e'
        return BencodeValue{std::move(dict)};
    }

    [[nodiscard]] std::string_view SliceStringView(std::size_t start, std::size_t end) const noexcept {
        return {
            reinterpret_cast<const char*>(bytes_.data() + start),
            end - start
        };
    }

    std::span<const std::byte> bytes_;
    std::size_t max_depth_;
    std::size_t pos_{0};
    std::optional<std::pair<std::size_t, std::size_t>> raw_info_range_;
};

void AppendString(std::vector<std::byte>& out, std::string_view sv) {
    const auto* ptr = reinterpret_cast<const std::byte*>(sv.data());
    out.insert(out.end(), ptr, ptr + sv.size());
}

void EncodeRecursive(std::vector<std::byte>& out, const BencodeValue& value) {
    if (const auto* num = value.AsInt()) {
        AppendString(out, std::format("i{}e", *num));
        return;
    }
    if (const auto* str = value.AsBytes()) {
        AppendString(out, std::format("{}:", str->size()));
        AppendString(out, *str);
        return;
    }
    if (const auto* list = value.AsList()) {
        out.push_back(std::byte{'l'});
        for (const auto& elem : *list) {
            EncodeRecursive(out, elem);
        }
        out.push_back(std::byte{'e'});
        return;
    }
    if (const auto* dict = value.AsDict()) {
        out.push_back(std::byte{'d'});
        for (const auto& [k, v] : *dict) {
            AppendString(out, std::format("{}:", k.size()));
            AppendString(out, k);
            EncodeRecursive(out, v);
        }
        out.push_back(std::byte{'e'});
    }
}

} // namespace

Result<std::pair<BencodeValue, std::size_t>> DecodeBencodePrefix(
    std::span<const std::byte> data,
    std::size_t max_depth
) {
    Decoder decoder(data, max_depth);
    auto val = decoder.ParseRoot();
    if (!val) {
        return std::unexpected(val.error());
    }
    return std::pair<BencodeValue, std::size_t>{std::move(*val), decoder.Offset()};
}

Result<BencodeValue> DecodeBencode(std::span<const std::byte> data, std::size_t max_depth) {
    auto res = DecodeBencodePrefix(data, max_depth);
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->second != data.size()) {
        return MakeError(ErrorCode::ParseError, "Trailing bytes after Bencode value");
    }
    return std::move(res->first);
}

Result<std::pair<BencodeValue, std::span<const std::byte>>> DecodeTorrentWithRawInfo(
    std::span<const std::byte> data,
    std::size_t max_depth
) {
    Decoder decoder(data, max_depth);
    auto root = decoder.ParseRoot(true);
    if (!root) {
        return std::unexpected(root.error());
    }
    if (decoder.Offset() != data.size()) {
        return MakeError(ErrorCode::ParseError, "Trailing bytes after torrent Bencode root");
    }
    if (!root->IsDict()) {
        return MakeError(ErrorCode::ParseError, "Torrent root must be a Bencode dictionary");
    }
    const auto range = decoder.RawInfoRange();
    if (!range.has_value()) {
        return MakeError(ErrorCode::ParseError, "Torrent dictionary missing 'info' section");
    }
    const auto raw_info = data.subspan(range->first, range->second - range->first);
    return std::pair<BencodeValue, std::span<const std::byte>>{std::move(*root), raw_info};
}

std::vector<std::byte> EncodeBencode(const BencodeValue& value) {
    std::vector<std::byte> out;
    EncodeRecursive(out, value);
    return out;
}

} // namespace harbour
