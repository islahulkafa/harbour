#include "net/utp_codec.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace harbour {

namespace {

void WriteBe16(std::byte* dst, std::uint16_t v) noexcept {
    dst[0] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    dst[1] = static_cast<std::byte>(v & 0xFFU);
}

void WriteBe32(std::byte* dst, std::uint32_t v) noexcept {
    dst[0] = static_cast<std::byte>((v >> 24U) & 0xFFU);
    dst[1] = static_cast<std::byte>((v >> 16U) & 0xFFU);
    dst[2] = static_cast<std::byte>((v >> 8U) & 0xFFU);
    dst[3] = static_cast<std::byte>(v & 0xFFU);
}

[[nodiscard]] std::uint16_t ReadBe16(const std::byte* src) noexcept {
    return (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(src[0])) << 8U) |
           static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(src[1]));
}

[[nodiscard]] std::uint32_t ReadBe32(const std::byte* src) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[0])) << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[1])) << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[2])) << 8U) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(src[3]));
}

} // namespace

bool IsLikelyUtpPacket(std::span<const std::byte> data) noexcept {
    if (data.size() < kUtpHeaderSize) {
        return false;
    }
    const auto b0 = std::to_integer<std::uint8_t>(data[0]);
    const std::uint8_t ver = b0 & 0x0FU;
    const std::uint8_t type = (b0 >> 4U) & 0x0FU;
    return ver == 1U && type <= static_cast<std::uint8_t>(UtpPacketType::Syn);
}

std::vector<std::byte> EncodeUtpPacket(
    const UtpHeader& header,
    std::span<const std::uint8_t> sack_bitmask,
    std::span<const std::byte> payload
) {
    const bool has_sack = !sack_bitmask.empty();
    const std::size_t ext_len = has_sack ? (2U + sack_bitmask.size()) : 0U;
    std::vector<std::byte> out(kUtpHeaderSize + ext_len + payload.size());

    const std::uint8_t type_ver = static_cast<std::uint8_t>(
        ((static_cast<std::uint8_t>(header.type) & 0x0FU) << 4U) | (header.version & 0x0FU)
    );
    out[0] = static_cast<std::byte>(type_ver);
    out[1] = static_cast<std::byte>(has_sack ? 1U : header.extension);
    WriteBe16(&out[2], header.connection_id);
    WriteBe32(&out[4], header.timestamp_us);
    WriteBe32(&out[8], header.timestamp_diff_us);
    WriteBe32(&out[12], header.wnd_size);
    WriteBe16(&out[16], header.seq_nr);
    WriteBe16(&out[18], header.ack_nr);

    std::size_t pos = kUtpHeaderSize;
    if (has_sack) {
        out[pos] = std::byte{0};
        out[pos + 1U] = static_cast<std::byte>(sack_bitmask.size());
        std::memcpy(&out[pos + 2U], sack_bitmask.data(), sack_bitmask.size());
        pos += ext_len;
    }
    if (!payload.empty()) {
        std::memcpy(&out[pos], payload.data(), payload.size());
    }
    return out;
}

Result<UtpDecodedPacket> DecodeUtpPacket(std::span<const std::byte> data) {
    if (data.size() < kUtpHeaderSize) {
        return MakeError(ErrorCode::ParseError, "uTP packet shorter than 20 bytes");
    }
    const auto b0 = std::to_integer<std::uint8_t>(data[0]);
    const std::uint8_t raw_type = (b0 >> 4U) & 0x0FU;
    const std::uint8_t version = b0 & 0x0FU;
    if (version != 1U || raw_type > static_cast<std::uint8_t>(UtpPacketType::Syn)) {
        return MakeError(ErrorCode::ProtocolError, "Invalid uTP version or packet type");
    }

    UtpDecodedPacket pkt;
    pkt.header.type = static_cast<UtpPacketType>(raw_type);
    pkt.header.version = version;
    pkt.header.extension = std::to_integer<std::uint8_t>(data[1]);
    pkt.header.connection_id = ReadBe16(&data[2]);
    pkt.header.timestamp_us = ReadBe32(&data[4]);
    pkt.header.timestamp_diff_us = ReadBe32(&data[8]);
    pkt.header.wnd_size = ReadBe32(&data[12]);
    pkt.header.seq_nr = ReadBe16(&data[16]);
    pkt.header.ack_nr = ReadBe16(&data[18]);

    std::size_t pos = kUtpHeaderSize;
    std::uint8_t next_ext = pkt.header.extension;
    while (next_ext != 0U) {
        if (pos + 2U > data.size()) {
            return MakeError(ErrorCode::ParseError, "Truncated uTP extension header");
        }
        const std::uint8_t ext_next = std::to_integer<std::uint8_t>(data[pos]);
        const std::uint8_t ext_len = std::to_integer<std::uint8_t>(data[pos + 1U]);
        pos += 2U;
        if (pos + ext_len > data.size()) {
            return MakeError(ErrorCode::ParseError, "Truncated uTP extension payload");
        }
        if (next_ext == 1U) {
            pkt.sack_bitmask.resize(ext_len);
            for (std::size_t i = 0; i < ext_len; ++i) {
                pkt.sack_bitmask[i] = std::to_integer<std::uint8_t>(data[pos + i]);
            }
        }
        pos += ext_len;
        next_ext = ext_next;
    }

    pkt.payload = data.subspan(pos);
    return pkt;
}

LedbatController::LedbatController() noexcept {
    base_buckets_.fill((std::numeric_limits<std::uint32_t>::max)());
}

void LedbatController::AdvanceBuckets(std::uint64_t now_us) noexcept {
    if (!has_sample_) {
        bucket_start_us_ = now_us;
        return;
    }
    while (now_us >= bucket_start_us_ + kBucketDurationUs) {
        bucket_start_us_ += kBucketDurationUs;
        for (std::size_t i = kBaseDelayBuckets - 1U; i > 0U; --i) {
            base_buckets_[i] = base_buckets_[i - 1U];
        }
        base_buckets_[0] = (std::numeric_limits<std::uint32_t>::max)();
    }
}

void LedbatController::OnDelaySample(std::uint32_t delay_us, std::uint64_t now_us) noexcept {
    AdvanceBuckets(now_us);
    has_sample_ = true;
    base_buckets_[0] = std::min(base_buckets_[0], delay_us);
    std::uint32_t min_delay = (std::numeric_limits<std::uint32_t>::max)();
    for (std::uint32_t b : base_buckets_) {
        min_delay = std::min(min_delay, b);
    }
    cached_base_delay_us_ = min_delay;
}

void LedbatController::OnBytesAcked(
    std::uint32_t acked_bytes,
    std::uint32_t latest_delay_us,
    std::uint64_t now_us
) noexcept {
    if (acked_bytes == 0U) {
        return;
    }
    OnDelaySample(latest_delay_us, now_us);

    const std::int64_t queuing_delay =
        static_cast<std::int64_t>(latest_delay_us) - static_cast<std::int64_t>(cached_base_delay_us_);
    const double off_target = std::clamp(
        (static_cast<double>(kTargetDelayUs) - static_cast<double>(queuing_delay)) /
            static_cast<double>(kTargetDelayUs),
        -1.0,
        1.0
    );
    const double delta = off_target * static_cast<double>(acked_bytes) *
        static_cast<double>(kUtpMaxPayload) / static_cast<double>(cwnd_bytes_);
    const double next_cwnd = static_cast<double>(cwnd_bytes_) + delta;
    cwnd_bytes_ = static_cast<std::uint32_t>(std::clamp(
        next_cwnd,
        static_cast<double>(kMinCwndBytes),
        static_cast<double>(kMaxCwndBytes)
    ));
}

void LedbatController::OnPacketLoss() noexcept {
    cwnd_bytes_ = std::max(kMinCwndBytes, cwnd_bytes_ / 2U);
}

} // namespace harbour
