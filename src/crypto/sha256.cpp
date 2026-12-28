#include "crypto/sha256.hpp"

#include <cstring>

#include "harbour_ffi.h"

namespace harbour {

namespace {

[[nodiscard]] HarbourSha256State ToFfiState(const std::array<std::uint32_t, 8>& state,
                                            const std::array<std::byte, 64>& buffer,
                                            std::uint64_t total_bits,
                                            std::size_t buffer_used) noexcept {
    HarbourSha256State st{};
    std::memcpy(st.state, state.data(), sizeof(st.state));
    std::memcpy(st.buffer, buffer.data(), sizeof(st.buffer));
    st.total_bits = total_bits;
    st.buffer_used = buffer_used;
    return st;
}

void FromFfiState(const HarbourSha256State& st,
                  std::array<std::uint32_t, 8>& state,
                  std::array<std::byte, 64>& buffer,
                  std::uint64_t& total_bits,
                  std::size_t& buffer_used) noexcept {
    std::memcpy(state.data(), st.state, sizeof(st.state));
    std::memcpy(buffer.data(), st.buffer, sizeof(st.buffer));
    total_bits = st.total_bits;
    buffer_used = st.buffer_used;
}

} // namespace

Sha256::Sha256() noexcept {
    HarbourSha256State st{};
    harbour_rs_sha256_init(&st);
    FromFfiState(st, state_, buffer_, total_bits_, buffer_used_);
}

void Sha256::TransformBlock(const std::byte* block) noexcept {
    (void)block;
}

void Sha256::Update(std::span<const std::byte> data) noexcept {
    HarbourSha256State st = ToFfiState(state_, buffer_, total_bits_, buffer_used_);
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    harbour_rs_sha256_update(&st, ptr, data.size());
    FromFfiState(st, state_, buffer_, total_bits_, buffer_used_);
}

void Sha256::Update(std::string_view text) noexcept {
    Update(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(text.data()),
        text.size()
    ));
}

Sha256Hash Sha256::Finalize() noexcept {
    HarbourSha256State st = ToFfiState(state_, buffer_, total_bits_, buffer_used_);
    Sha256Hash digest{};
    harbour_rs_sha256_finalize(&st, reinterpret_cast<std::uint8_t*>(digest.data()));
    FromFfiState(st, state_, buffer_, total_bits_, buffer_used_);
    return digest;
}

Sha256Hash Sha256Digest(std::span<const std::byte> data) noexcept {
    Sha256Hash digest{};
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    harbour_rs_sha256_digest(ptr, data.size(), reinterpret_cast<std::uint8_t*>(digest.data()));
    return digest;
}

Sha256Hash Sha256Digest(std::string_view text) noexcept {
    return Sha256Digest(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(text.data()),
        text.size()
    ));
}

} // namespace harbour
