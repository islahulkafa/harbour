#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

struct JsonValue;
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::map<std::string, JsonValue, std::less<>>;

struct JsonValue {
    using Storage = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, JsonArray,
                                 JsonObject>;

    Storage data{nullptr};

    JsonValue() noexcept = default;
    JsonValue(std::nullptr_t) noexcept : data(nullptr) {}
    JsonValue(bool v) noexcept : data(v) {}
    JsonValue(int v) noexcept : data(static_cast<std::int64_t>(v)) {}
    JsonValue(std::int64_t v) noexcept : data(v) {}
    JsonValue(std::uint64_t v) noexcept : data(static_cast<std::int64_t>(v)) {}
    JsonValue(double v) noexcept : data(v) {}
    JsonValue(const char* v) : data(std::string(v != nullptr ? v : "")) {}
    JsonValue(std::string_view v) : data(std::string(v)) {}
    JsonValue(std::string v) noexcept : data(std::move(v)) {}
    JsonValue(JsonArray v) noexcept : data(std::move(v)) {}
    JsonValue(JsonObject v) noexcept : data(std::move(v)) {}

    [[nodiscard]] bool IsNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool IsBool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool IsInt() const noexcept { return std::holds_alternative<std::int64_t>(data); }
    [[nodiscard]] bool IsDouble() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool IsNumber() const noexcept { return IsInt() || IsDouble(); }
    [[nodiscard]] bool IsString() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool IsArray() const noexcept { return std::holds_alternative<JsonArray>(data); }
    [[nodiscard]] bool IsObject() const noexcept { return std::holds_alternative<JsonObject>(data); }

    [[nodiscard]] std::optional<bool> AsBool() const noexcept {
        if (const auto* p = std::get_if<bool>(&data)) {
            return *p;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::int64_t> AsInt() const noexcept {
        if (const auto* p = std::get_if<std::int64_t>(&data)) {
            return *p;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<double> AsNumber() const noexcept {
        if (const auto* p = std::get_if<double>(&data)) {
            return *p;
        }
        if (const auto* p = std::get_if<std::int64_t>(&data)) {
            return static_cast<double>(*p);
        }
        return std::nullopt;
    }

    [[nodiscard]] const std::string* AsString() const noexcept {
        return std::get_if<std::string>(&data);
    }

    [[nodiscard]] const JsonArray* AsArray() const noexcept { return std::get_if<JsonArray>(&data); }

    [[nodiscard]] const JsonObject* AsObject() const noexcept {
        return std::get_if<JsonObject>(&data);
    }

    [[nodiscard]] bool operator==(const JsonValue&) const = default;
};

[[nodiscard]] Result<JsonValue> ParseJson(std::string_view text);
[[nodiscard]] std::string SerializeJson(const JsonValue& value);

} // namespace harbour
