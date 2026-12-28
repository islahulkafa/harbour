#include "net/utp_codec.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#include "core/rust_ffi.hpp"

namespace harbour {

bool IsLikelyUtpPacket(std::span<const std::byte> data) noexcept {
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    return harbour_rs_utp_is_likely(ptr, data.size());
}

std::vector<std::byte> EncodeUtpPacket(
    const UtpHeader& header,
    std::span<const std::uint8_t> sack_bitmask,
    std::span<const std::byte> payload
) {
    const HarbourUtpHeader ffi_hdr{
        .type = static_cast<std::uint8_t>(header.type),
        .version = header.version,
        .extension = header.extension,
        .connection_id = header.connection_id,
        .timestamp_us = header.timestamp_us,
        .timestamp_diff_us = header.timestamp_diff_us,
        .wnd_size = header.wnd_size,
        .seq_nr = header.seq_nr,
        .ack_nr = header.ack_nr,
    };
    ffi::ScopedFfiBytes out;
    ffi::ScopedFfiBytes err;
    const auto* sack_ptr = sack_bitmask.empty() ? nullptr : sack_bitmask.data();
    const auto* pay_ptr =
        payload.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(payload.data());
    if (harbour_rs_utp_encode(&ffi_hdr, sack_ptr, sack_bitmask.size(), pay_ptr, payload.size(),
                              &out.raw, &err.raw) != HARBOUR_FFI_OK) {
        return {};
    }
    return out.ToVector();
}

Result<UtpDecodedPacket> DecodeUtpPacket(std::span<const std::byte> data) {
    HarbourUtpDecodedPacket ffi_pkt{};
    ffi::ScopedFfiBytes err;
    const auto* ptr =
        data.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(data.data());
    const auto status = harbour_rs_utp_decode(ptr, data.size(), &ffi_pkt, &err.raw);
    ffi::ScopedFfiBytes sack_guard(ffi_pkt.sack_bitmask);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }

    UtpDecodedPacket pkt;
    pkt.header.type = static_cast<UtpPacketType>(ffi_pkt.header.type);
    pkt.header.version = ffi_pkt.header.version;
    pkt.header.extension = ffi_pkt.header.extension;
    pkt.header.connection_id = ffi_pkt.header.connection_id;
    pkt.header.timestamp_us = ffi_pkt.header.timestamp_us;
    pkt.header.timestamp_diff_us = ffi_pkt.header.timestamp_diff_us;
    pkt.header.wnd_size = ffi_pkt.header.wnd_size;
    pkt.header.seq_nr = ffi_pkt.header.seq_nr;
    pkt.header.ack_nr = ffi_pkt.header.ack_nr;
    if (sack_guard.raw.len > 0 && sack_guard.raw.data != nullptr) {
        pkt.sack_bitmask.assign(sack_guard.raw.data, sack_guard.raw.data + sack_guard.raw.len);
    }
    if (ffi_pkt.payload_offset <= data.size() &&
        ffi_pkt.payload_len <= data.size() - ffi_pkt.payload_offset) {
        pkt.payload = data.subspan(ffi_pkt.payload_offset, ffi_pkt.payload_len);
    }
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
