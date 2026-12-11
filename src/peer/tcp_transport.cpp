#include "peer/tcp_transport.hpp"

#include <cstring>
#include <format>

namespace harbour {

TcpTransport::TcpTransport(NativeSocket socket, Endpoint remote, bool connected)
    : socket_(std::move(socket)), remote_(remote), connected_(connected) {}

Result<TcpTransport> TcpTransport::ConnectNonBlocking(const Endpoint& remote,
                                                      const std::optional<IpAddress>& bind_ip) {
    auto sock = NativeSocket::CreateTcp(remote.ip.IsV6());
    if (!sock) {
        return std::unexpected(sock.error());
    }
    if (auto nb = sock->SetNonBlocking(true); !nb) {
        return std::unexpected(nb.error());
    }
    if (bind_ip.has_value()) {
        if (bind_ip->IsV6() != remote.ip.IsV6()) {
            return MakeError(ErrorCode::NetworkError,
                             "Bound interface IP family mismatch for peer");
        }
        if (auto b = sock->Bind(Endpoint{*bind_ip, 0}); !b) {
            return std::unexpected(b.error());
        }
    }
    auto conn = sock->Connect(remote);
    if (!conn) {
        return std::unexpected(conn.error());
    }
    return TcpTransport(std::move(*sock), remote, *conn);
}

NativeSocketHandle TcpTransport::NativeHandle() const noexcept { return socket_.NativeHandle(); }

void TcpTransport::EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept {
    tx_cipher_ = tx_cipher;
    rx_cipher_ = rx_cipher;
}

Result<bool> TcpTransport::StepConnect() {
    if (connected_) {
        return true;
    }
    auto err = socket_.GetSocketError();
    if (!err) {
        return std::unexpected(err.error());
    }
    if (*err != 0) {
        return MakeError(ErrorCode::NetworkError, std::format("TCP connect failed (err {})", *err));
    }
    connected_ = true;
    return true;
}

Result<IoTransfer> TcpTransport::Send(std::span<const std::byte> data) {
    if (!tx_cipher_.has_value()) {
        return socket_.Send(data);
    }

    constexpr std::size_t kMaxBuffered = 65536U;
    std::size_t accepted = 0U;
    if (encrypted_scratch_.size() < kMaxBuffered && !data.empty()) {
        accepted = std::min(data.size(), kMaxBuffered - encrypted_scratch_.size());
        const std::size_t old_size = encrypted_scratch_.size();
        encrypted_scratch_.insert(encrypted_scratch_.end(), data.begin(),
                                  data.begin() + static_cast<std::ptrdiff_t>(accepted));
        tx_cipher_->ApplyInPlace(
            std::span<std::byte>(encrypted_scratch_.data() + old_size, accepted));
    }

    bool would_block = false;
    while (!encrypted_scratch_.empty()) {
        auto res = socket_.Send(encrypted_scratch_);
        if (!res) {
            return std::unexpected(res.error());
        }
        if (res->bytes > 0) {
            encrypted_scratch_.erase(encrypted_scratch_.begin(),
                                     encrypted_scratch_.begin() +
                                         static_cast<std::ptrdiff_t>(res->bytes));
        }
        if (res->would_block || res->bytes == 0U) {
            would_block = true;
            break;
        }
    }
    return IoTransfer{
        .bytes = accepted, .would_block = would_block && accepted == 0U, .closed = false};
}

Result<IoTransfer> TcpTransport::Recv(std::span<std::byte> buffer) {
    auto res = socket_.Recv(buffer);
    if (res.has_value() && res->bytes > 0 && rx_cipher_.has_value()) {
        rx_cipher_->ApplyInPlace(buffer.subspan(0, res->bytes));
    }
    return res;
}

void TcpTransport::Close() noexcept {
    socket_.Close();
    connected_ = false;
}

} // namespace harbour
