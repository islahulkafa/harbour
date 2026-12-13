#include "api/json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <format>

namespace harbour {

namespace {

constexpr std::size_t kMaxJsonDepth = 64U;

void AppendUtf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

class JsonParser {
public:
    explicit JsonParser(std::string_view input) noexcept : input_(input) {}

    Result<JsonValue> ParseRoot() {
        SkipWs();
        auto val = ParseValue(0U);
        if (!val) {
            return val;
        }
        SkipWs();
        if (pos_ != input_.size()) {
            return MakeError(ErrorCode::ParseError, "Trailing characters after JSON value");
        }
        return val;
    }

private:
    void SkipWs() noexcept {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    Result<JsonValue> ParseValue(std::size_t depth) {
        if (depth > kMaxJsonDepth) {
            return MakeError(ErrorCode::ParseError, "JSON nesting exceeds maximum depth");
        }
        SkipWs();
        if (pos_ >= input_.size()) {
            return MakeError(ErrorCode::ParseError, "Unexpected end of JSON input");
        }
        const char c = input_[pos_];
        if (c == 'n') {
            return ParseLiteral("null", JsonValue{nullptr});
        }
        if (c == 't') {
            return ParseLiteral("true", JsonValue{true});
        }
        if (c == 'f') {
            return ParseLiteral("false", JsonValue{false});
        }
        if (c == '"') {
            auto s = ParseString();
            if (!s) {
                return std::unexpected(s.error());
            }
            return JsonValue{std::move(*s)};
        }
        if (c == '[') {
            return ParseArray(depth + 1U);
        }
        if (c == '{') {
            return ParseObject(depth + 1U);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return ParseNumber();
        }
        return MakeError(ErrorCode::ParseError, "Unexpected character in JSON");
    }

    Result<JsonValue> ParseLiteral(std::string_view lit, JsonValue val) {
        if (input_.substr(pos_, lit.size()) != lit) {
            return MakeError(ErrorCode::ParseError, "Invalid JSON literal");
        }
        pos_ += lit.size();
        return val;
    }

    Result<std::uint16_t> ParseHex4() {
        if (pos_ + 4U > input_.size()) {
            return MakeError(ErrorCode::ParseError, "Truncated \\u escape in JSON");
        }
        std::uint16_t val = 0U;
        for (std::size_t i = 0U; i < 4U; ++i) {
            const char c = input_[pos_ + i];
            std::uint16_t nib = 0U;
            if (c >= '0' && c <= '9') {
                nib = static_cast<std::uint16_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                nib = static_cast<std::uint16_t>(10 + c - 'a');
            } else if (c >= 'A' && c <= 'F') {
                nib = static_cast<std::uint16_t>(10 + c - 'A');
            } else {
                return MakeError(ErrorCode::ParseError, "Invalid hex digit in \\u escape");
            }
            val = static_cast<std::uint16_t>((val << 4U) | nib);
        }
        pos_ += 4U;
        return val;
    }

    Result<std::string> ParseString() {
        if (pos_ >= input_.size() || input_[pos_] != '"') {
            return MakeError(ErrorCode::ParseError, "Expected JSON string");
        }
        ++pos_;
        std::string out;
        while (pos_ < input_.size()) {
            const char c = input_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20U) {
                return MakeError(ErrorCode::ParseError, "Unescaped control char in JSON string");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= input_.size()) {
                return MakeError(ErrorCode::ParseError, "Unterminated escape in JSON string");
            }
            const char esc = input_[pos_++];
            switch (esc) {
            case '"':
                out.push_back('"');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '/':
                out.push_back('/');
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                auto u1 = ParseHex4();
                if (!u1) {
                    return std::unexpected(u1.error());
                }
                std::uint32_t cp = *u1;
                if (cp >= 0xD800U && cp <= 0xDBFFU) {
                    if (pos_ + 2U <= input_.size() && input_[pos_] == '\\' &&
                        input_[pos_ + 1U] == 'u') {
                        pos_ += 2U;
                        auto u2 = ParseHex4();
                        if (!u2) {
                            return std::unexpected(u2.error());
                        }
                        if (*u2 >= 0xDC00U && *u2 <= 0xDFFFU) {
                            cp = 0x10000U + (((cp - 0xD800U) << 10U) | (*u2 - 0xDC00U));
                        } else {
                            return MakeError(ErrorCode::ParseError, "Invalid UTF-16 surrogate pair");
                        }
                    } else {
                        return MakeError(ErrorCode::ParseError, "Unpaired UTF-16 high surrogate");
                    }
                } else if (cp >= 0xDC00U && cp <= 0xDFFFU) {
                    return MakeError(ErrorCode::ParseError, "Unexpected UTF-16 low surrogate");
                }
                AppendUtf8(out, cp);
                break;
            }
            default:
                return MakeError(ErrorCode::ParseError, "Invalid JSON escape sequence");
            }
        }
        return MakeError(ErrorCode::ParseError, "Unterminated JSON string");
    }

    Result<JsonValue> ParseNumber() {
        const std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= input_.size()) {
            return MakeError(ErrorCode::ParseError, "Invalid JSON number");
        }
        if (input_[pos_] == '0') {
            ++pos_;
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            return MakeError(ErrorCode::ParseError, "Invalid JSON number");
        }
        bool is_float = false;
        if (pos_ < input_.size() && input_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return MakeError(ErrorCode::ParseError, "Invalid fraction in JSON number");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return MakeError(ErrorCode::ParseError, "Invalid exponent in JSON number");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }

        const std::string_view token = input_.substr(start, pos_ - start);
        if (!is_float) {
            std::int64_t iv = 0;
            const auto res = std::from_chars(token.data(), token.data() + token.size(), iv);
            if (res.ec == std::errc{} && res.ptr == token.data() + token.size()) {
                return JsonValue{iv};
            }
        }
        double dv = 0.0;
        const auto res = std::from_chars(token.data(), token.data() + token.size(), dv);
        if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || !std::isfinite(dv)) {
            return MakeError(ErrorCode::ParseError, "JSON number out of range");
        }
        return JsonValue{dv};
    }

    Result<JsonValue> ParseArray(std::size_t depth) {
        ++pos_; // '['
        JsonArray arr;
        SkipWs();
        if (pos_ < input_.size() && input_[pos_] == ']') {
            ++pos_;
            return JsonValue{std::move(arr)};
        }
        while (true) {
            auto elem = ParseValue(depth);
            if (!elem) {
                return elem;
            }
            arr.push_back(std::move(*elem));
            SkipWs();
            if (pos_ >= input_.size()) {
                return MakeError(ErrorCode::ParseError, "Unterminated JSON array");
            }
            if (input_[pos_] == ']') {
                ++pos_;
                return JsonValue{std::move(arr)};
            }
            if (input_[pos_] != ',') {
                return MakeError(ErrorCode::ParseError, "Expected ',' or ']' in JSON array");
            }
            ++pos_;
        }
    }

    Result<JsonValue> ParseObject(std::size_t depth) {
        ++pos_; // '{'
        JsonObject obj;
        SkipWs();
        if (pos_ < input_.size() && input_[pos_] == '}') {
            ++pos_;
            return JsonValue{std::move(obj)};
        }
        while (true) {
            SkipWs();
            auto key = ParseString();
            if (!key) {
                return std::unexpected(key.error());
            }
            SkipWs();
            if (pos_ >= input_.size() || input_[pos_] != ':') {
                return MakeError(ErrorCode::ParseError, "Expected ':' in JSON object");
            }
            ++pos_;
            auto val = ParseValue(depth);
            if (!val) {
                return val;
            }
            obj.insert_or_assign(std::move(*key), std::move(*val));
            SkipWs();
            if (pos_ >= input_.size()) {
                return MakeError(ErrorCode::ParseError, "Unterminated JSON object");
            }
            if (input_[pos_] == '}') {
                ++pos_;
                return JsonValue{std::move(obj)};
            }
            if (input_[pos_] != ',') {
                return MakeError(ErrorCode::ParseError, "Expected ',' or '}' in JSON object");
            }
            ++pos_;
        }
    }

    std::string_view input_;
    std::size_t pos_{0U};
};

void AppendEscapedString(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20U) {
                char buf[7]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void SerializeInto(std::string& out, const JsonValue& v) {
    if (v.IsNull()) {
        out += "null";
    } else if (const auto b = v.AsBool()) {
        out += (*b ? "true" : "false");
    } else if (const auto i = v.AsInt()) {
        out += std::to_string(*i);
    } else if (v.IsDouble()) {
        const double d = *v.AsNumber();
        if (!std::isfinite(d)) {
            out += "null";
        } else {
            out += std::format("{}", d);
        }
    } else if (const auto* s = v.AsString()) {
        AppendEscapedString(out, *s);
    } else if (const auto* arr = v.AsArray()) {
        out.push_back('[');
        for (std::size_t idx = 0U; idx < arr->size(); ++idx) {
            if (idx > 0U) {
                out.push_back(',');
            }
            SerializeInto(out, (*arr)[idx]);
        }
        out.push_back(']');
    } else if (const auto* obj = v.AsObject()) {
        out.push_back('{');
        bool first = true;
        for (const auto& [k, val] : *obj) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            AppendEscapedString(out, k);
            out.push_back(':');
            SerializeInto(out, val);
        }
        out.push_back('}');
    }
}

} // namespace

Result<JsonValue> ParseJson(std::string_view text) {
    JsonParser parser(text);
    return parser.ParseRoot();
}

std::string SerializeJson(const JsonValue& value) {
    std::string out;
    out.reserve(128U);
    SerializeInto(out, value);
    return out;
}

} // namespace harbour
