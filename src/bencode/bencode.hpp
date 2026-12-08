#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {

struct BencodeValue;

using BencodeInt = std::int64_t;
using BencodeBytes = std::string;
using BencodeList = std::vector<BencodeValue>;
using BencodeDict = std::map<std::string, BencodeValue, std::less<>>;

struct BencodeValue {
    using Variant = std::variant<BencodeInt, BencodeBytes, BencodeList, BencodeDict>;

    Variant data;

    BencodeValue() : data(BencodeInt{0}) {}
    explicit BencodeValue(BencodeInt v) : data(v) {}
    explicit BencodeValue(BencodeBytes v) : data(std::move(v)) {}
    explicit BencodeValue(BencodeList v) : data(std::move(v)) {}
    explicit BencodeValue(BencodeDict v) : data(std::move(v)) {}

    [[nodiscard]] bool IsInt() const noexcept { return std::holds_alternative<BencodeInt>(data); }
    [[nodiscard]] bool IsBytes() const noexcept { return std::holds_alternative<BencodeBytes>(data); }
    [[nodiscard]] bool IsList() const noexcept { return std::holds_alternative<BencodeList>(data); }
    [[nodiscard]] bool IsDict() const noexcept { return std::holds_alternative<BencodeDict>(data); }

    [[nodiscard]] const BencodeInt* AsInt() const noexcept { return std::get_if<BencodeInt>(&data); }
    [[nodiscard]] const BencodeBytes* AsBytes() const noexcept { return std::get_if<BencodeBytes>(&data); }
    [[nodiscard]] const BencodeList* AsList() const noexcept { return std::get_if<BencodeList>(&data); }
    [[nodiscard]] const BencodeDict* AsDict() const noexcept { return std::get_if<BencodeDict>(&data); }

    [[nodiscard]] BencodeDict* AsDictMut() noexcept { return std::get_if<BencodeDict>(&data); }
    [[nodiscard]] BencodeList* AsListMut() noexcept { return std::get_if<BencodeList>(&data); }
};

[[nodiscard]] Result<BencodeValue> DecodeBencode(
    std::span<const std::byte> data,
    std::size_t max_depth = 64
);

[[nodiscard]] Result<std::pair<BencodeValue, std::size_t>> DecodeBencodePrefix(
    std::span<const std::byte> data,
    std::size_t max_depth = 64
);

[[nodiscard]] Result<std::pair<BencodeValue, std::span<const std::byte>>> DecodeTorrentWithRawInfo(
    std::span<const std::byte> data,
    std::size_t max_depth = 64
);

[[nodiscard]] std::vector<std::byte> EncodeBencode(const BencodeValue& value);

} // namespace harbour
