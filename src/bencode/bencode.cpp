#include "bencode/bencode.hpp"

#include "core/rust_ffi.hpp"

namespace harbour {

namespace {

[[nodiscard]] Result<BencodeValue> ReconstructNode(const HarbourBencodeNode* nodes,
                                                   std::size_t nodes_len,
                                                   std::size_t& idx,
                                                   std::span<const std::byte> input) {
    if (idx >= nodes_len) {
        return MakeError(ErrorCode::InternalFault, "Truncated Bencode node stream from Rust");
    }
    const auto& node = nodes[idx++];
    switch (static_cast<HarbourBencodeTag>(node.tag)) {
    case HARBOUR_BENCODE_INT:
        return BencodeValue{node.int_val};
    case HARBOUR_BENCODE_BYTES:
        if (node.offset > input.size() || node.len > input.size() - node.offset) {
            return MakeError(ErrorCode::OutOfRange, "Bencode byte slice out of bounds");
        }
        return BencodeValue{std::string(
            reinterpret_cast<const char*>(input.data() + node.offset),
            node.len
        )};
    case HARBOUR_BENCODE_LIST: {
        BencodeList list;
        list.reserve(node.len);
        for (std::size_t i = 0; i < node.len; ++i) {
            auto elem = ReconstructNode(nodes, nodes_len, idx, input);
            if (!elem) {
                return std::unexpected(elem.error());
            }
            list.push_back(std::move(*elem));
        }
        return BencodeValue{std::move(list)};
    }
    case HARBOUR_BENCODE_DICT: {
        BencodeDict dict;
        for (std::size_t i = 0; i < node.len; ++i) {
            auto key = ReconstructNode(nodes, nodes_len, idx, input);
            if (!key) {
                return std::unexpected(key.error());
            }
            const auto* key_str = key->AsBytes();
            if (key_str == nullptr) {
                return MakeError(ErrorCode::ParseError, "Bencode dict key must be byte string");
            }
            auto val = ReconstructNode(nodes, nodes_len, idx, input);
            if (!val) {
                return std::unexpected(val.error());
            }
            dict.insert_or_assign(*key_str, std::move(*val));
        }
        return BencodeValue{std::move(dict)};
    }
    }
    return MakeError(ErrorCode::InternalFault, "Unknown Bencode node tag from Rust");
}

void FlattenForEncode(const BencodeValue& value,
                      std::vector<HarbourBencodeNode>& nodes,
                      std::vector<std::uint8_t>& slab) {
    if (const auto* num = value.AsInt()) {
        nodes.push_back(HarbourBencodeNode{
            .tag = static_cast<std::uint8_t>(HARBOUR_BENCODE_INT),
            .int_val = *num,
            .offset = 0,
            .len = 0,
        });
        return;
    }
    if (const auto* str = value.AsBytes()) {
        const std::size_t offset = slab.size();
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(str->data());
        slab.insert(slab.end(), ptr, ptr + str->size());
        nodes.push_back(HarbourBencodeNode{
            .tag = static_cast<std::uint8_t>(HARBOUR_BENCODE_BYTES),
            .int_val = 0,
            .offset = offset,
            .len = str->size(),
        });
        return;
    }
    if (const auto* list = value.AsList()) {
        nodes.push_back(HarbourBencodeNode{
            .tag = static_cast<std::uint8_t>(HARBOUR_BENCODE_LIST),
            .int_val = 0,
            .offset = 0,
            .len = list->size(),
        });
        for (const auto& elem : *list) {
            FlattenForEncode(elem, nodes, slab);
        }
        return;
    }
    if (const auto* dict = value.AsDict()) {
        nodes.push_back(HarbourBencodeNode{
            .tag = static_cast<std::uint8_t>(HARBOUR_BENCODE_DICT),
            .int_val = 0,
            .offset = 0,
            .len = dict->size(),
        });
        for (const auto& [k, v] : *dict) {
            const std::size_t offset = slab.size();
            const auto* ptr = reinterpret_cast<const std::uint8_t*>(k.data());
            slab.insert(slab.end(), ptr, ptr + k.size());
            nodes.push_back(HarbourBencodeNode{
                .tag = static_cast<std::uint8_t>(HARBOUR_BENCODE_BYTES),
                .int_val = 0,
                .offset = offset,
                .len = k.size(),
            });
            FlattenForEncode(v, nodes, slab);
        }
    }
}

} // namespace

Result<std::pair<BencodeValue, std::size_t>> DecodeBencodePrefix(
    std::span<const std::byte> data,
    std::size_t max_depth
) {
    ffi::ScopedBencodeResult res;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    const auto status = harbour_rs_bencode_decode(
        ptr, data.size(), max_depth, true, false, &res.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    std::size_t idx = 0;
    auto val = ReconstructNode(res.raw.nodes, res.raw.nodes_len, idx, data);
    if (!val) {
        return std::unexpected(val.error());
    }
    return std::pair<BencodeValue, std::size_t>{std::move(*val), res.raw.consumed};
}

Result<BencodeValue> DecodeBencode(std::span<const std::byte> data, std::size_t max_depth) {
    ffi::ScopedBencodeResult res;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    const auto status = harbour_rs_bencode_decode(
        ptr, data.size(), max_depth, false, false, &res.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    std::size_t idx = 0;
    return ReconstructNode(res.raw.nodes, res.raw.nodes_len, idx, data);
}

Result<std::pair<BencodeValue, std::span<const std::byte>>> DecodeTorrentWithRawInfo(
    std::span<const std::byte> data,
    std::size_t max_depth
) {
    ffi::ScopedBencodeResult res;
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    const auto status = harbour_rs_bencode_decode(
        ptr, data.size(), max_depth, false, true, &res.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }
    std::size_t idx = 0;
    auto root = ReconstructNode(res.raw.nodes, res.raw.nodes_len, idx, data);
    if (!root) {
        return std::unexpected(root.error());
    }
    if (!res.raw.has_raw_info || res.raw.raw_info_offset > data.size() ||
        res.raw.raw_info_len > data.size() - res.raw.raw_info_offset) {
        return MakeError(ErrorCode::ParseError, "Torrent dictionary missing 'info' section");
    }
    const auto raw_info = data.subspan(res.raw.raw_info_offset, res.raw.raw_info_len);
    return std::pair<BencodeValue, std::span<const std::byte>>{std::move(*root), raw_info};
}

std::vector<std::byte> EncodeBencode(const BencodeValue& value) {
    std::vector<HarbourBencodeNode> nodes;
    std::vector<std::uint8_t> slab;
    FlattenForEncode(value, nodes, slab);

    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes err;
    const auto status = harbour_rs_bencode_encode(
        nodes.data(), nodes.size(),
        slab.empty() ? nullptr : slab.data(), slab.size(),
        &out.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

} // namespace harbour
