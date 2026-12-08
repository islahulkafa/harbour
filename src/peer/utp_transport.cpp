#include "peer/utp_transport.hpp"

#include <algorithm>
#include <utility>

namespace harbour {

UtpTransport::UtpTransport(UtpManager& manager, UtpStreamId stream_id, Endpoint remote)
    : manager_(&manager), stream_id_(stream_id), remote_(remote) {}

UtpTransport::~UtpTransport() {
    Close();
}

UtpTransport::UtpTransport(UtpTransport&& other) noexcept
    : manager_(other.manager_),
      stream_id_(other.stream_id_),
      remote_(other.remote_),
      released_(other.released_),
      tx_cipher_(std::move(other.tx_cipher_)),
      rx_cipher_(std::move(other.rx_cipher_)),
      encrypted_scratch_(std::move(other.encrypted_scratch_)) {
    other.manager_ = nullptr;
    other.stream_id_ = 0;
    other.released_ = true;
}

UtpTransport& UtpTransport::operator=(UtpTransport&& other) noexcept {
    if (this != &other) {
        Close();
        manager_ = other.manager_;
        stream_id_ = other.stream_id_;
        remote_ = other.remote_;
        released_ = other.released_;
        tx_cipher_ = std::move(other.tx_cipher_);
        rx_cipher_ = std::move(other.rx_cipher_);
        encrypted_scratch_ = std::move(other.encrypted_scratch_);
        other.manager_ = nullptr;
        other.stream_id_ = 0;
        other.released_ = true;
    }
    return *this;
}

bool UtpTransport::IsConnected() const noexcept {
    if (manager_ == nullptr || released_) {
        return false;
    }
    return manager_->State(stream_id_) == UtpStreamState::Connected;
}

bool UtpTransport::HasPendingWrite() const noexcept {
    if (manager_ == nullptr || released_) {
        return false;
    }
    return !encrypted_scratch_.empty() || manager_->HasPendingWrite(stream_id_);
}

void UtpTransport::EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept {
    tx_cipher_ = tx_cipher;
    rx_cipher_ = rx_cipher;
}

Result<bool> UtpTransport::StepConnect() {
    if (manager_ == nullptr || released_) {
        return MakeError(ErrorCode::NetworkError, "uTP transport is closed");
    }
    const UtpStreamState st = manager_->State(stream_id_);
    if (st == UtpStreamState::Connected) {
        return true;
    }
    if (st == UtpStreamState::SynSent) {
        return false;
    }
    return MakeError(ErrorCode::NetworkError, "uTP connection failed or timed out");
}

Result<IoTransfer> UtpTransport::Send(std::span<const std::byte> data) {
    if (manager_ == nullptr || released_) {
        return MakeError(ErrorCode::NetworkError, "uTP transport is closed");
    }
    if (!tx_cipher_.has_value()) {
        return manager_->Send(stream_id_, data);
    }

    constexpr std::size_t kMaxBuffered = 65536U;
    std::size_t accepted = 0U;
    if (encrypted_scratch_.size() < kMaxBuffered && !data.empty()) {
        accepted = std::min(data.size(), kMaxBuffered - encrypted_scratch_.size());
        const std::size_t old_size = encrypted_scratch_.size();
        encrypted_scratch_.insert(
            encrypted_scratch_.end(),
            data.begin(),
            data.begin() + static_cast<std::ptrdiff_t>(accepted)
        );
        tx_cipher_->ApplyInPlace(
            std::span<std::byte>(encrypted_scratch_.data() + old_size, accepted)
        );
    }

    bool would_block = false;
    while (!encrypted_scratch_.empty()) {
        auto res = manager_->Send(stream_id_, encrypted_scratch_);
        if (!res) {
            return std::unexpected(res.error());
        }
        if (res->bytes > 0) {
            encrypted_scratch_.erase(
                encrypted_scratch_.begin(),
                encrypted_scratch_.begin() + static_cast<std::ptrdiff_t>(res->bytes)
            );
        }
        if (res->would_block || res->bytes == 0U) {
            would_block = true;
            break;
        }
    }
    return IoTransfer{.bytes = accepted, .would_block = would_block && accepted == 0U, .closed = false};
}

Result<IoTransfer> UtpTransport::Recv(std::span<std::byte> buffer) {
    if (manager_ == nullptr || released_) {
        return MakeError(ErrorCode::NetworkError, "uTP transport is closed");
    }
    auto res = manager_->Recv(stream_id_, buffer);
    if (res.has_value() && res->bytes > 0 && rx_cipher_.has_value()) {
        rx_cipher_->ApplyInPlace(buffer.subspan(0, res->bytes));
    }
    return res;
}

void UtpTransport::Close() noexcept {
    if (manager_ != nullptr && !released_) {
        manager_->Release(stream_id_);
        released_ = true;
    }
}

} // namespace harbour
