#include "peer/http_proxy_transport.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <utility>

#include "net/http_proxy.hpp"

namespace harbour {

HttpProxyTransport::HttpProxyTransport(NativeSocket proxy_socket, Endpoint remote_target,
                                       std::string username, std::string password)
    : socket_(std::move(proxy_socket)), remote_(remote_target), username_(std::move(username)),
      password_(std::move(password)) {}

Result<HttpProxyTransport> HttpProxyTransport::ConnectNonBlocking(const ProxySettings& proxy,
                                                                  Endpoint remote_target) {
    if (!proxy.enabled || proxy.host.empty() || proxy.port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "HTTP proxy is not configured");
    }
    auto eps = ResolveHost(proxy.host, proxy.port);
    if (!eps || eps->empty()) {
        return MakeError(ErrorCode::NetworkError, "Failed to resolve HTTP proxy host");
    }
    for (const auto& ep : *eps) {
        auto sock = NativeSocket::CreateTcp(ep.ip.IsV6());
        if (!sock || !sock->SetNonBlocking(true)) {
            continue;
        }
        auto conn = sock->Connect(ep);
        if (!conn) {
            continue;
        }
        return HttpProxyTransport(std::move(*sock), remote_target, proxy.username, proxy.password);
    }
    return MakeError(ErrorCode::NetworkError, "Failed to initiate TCP connection to HTTP proxy");
}

NativeSocketHandle HttpProxyTransport::NativeHandle() const noexcept {
    return socket_.NativeHandle();
}

PollEvents HttpProxyTransport::ConnectingPollEvents() const noexcept {
    if (stage_ == Stage::TcpConnecting || stage_ == Stage::SendConnect || !ctrl_tx_.empty()) {
        return PollEvents::Read | PollEvents::Write;
    }
    return PollEvents::Read;
}

void HttpProxyTransport::EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept {
    tx_cipher_ = tx_cipher;
    rx_cipher_ = rx_cipher;
}

Result<bool> HttpProxyTransport::PumpControlTx(Stage next_stage) {
    while (!ctrl_tx_.empty()) {
        auto sent = socket_.Send(ctrl_tx_);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->bytes > 0) {
            ctrl_tx_.erase(ctrl_tx_.begin(),
                           ctrl_tx_.begin() + static_cast<std::ptrdiff_t>(sent->bytes));
        }
        if (sent->would_block || sent->bytes == 0U) {
            return false;
        }
    }
    stage_ = next_stage;
    return true;
}

Result<bool> HttpProxyTransport::PumpControlRx() {
    std::array<std::byte, 512> tmp{};
    auto rec = socket_.Recv(tmp);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->bytes > 0) {
        ctrl_rx_.insert(ctrl_rx_.end(), tmp.begin(),
                        tmp.begin() + static_cast<std::ptrdiff_t>(rec->bytes));
    }
    if (rec->closed && rec->bytes == 0U) {
        return MakeError(ErrorCode::NetworkError,
                         "HTTP proxy closed connection during CONNECT handshake");
    }
    return rec->bytes > 0U;
}

Result<bool> HttpProxyTransport::StepConnect() {
    while (stage_ != Stage::Ready && stage_ != Stage::Closed) {
        if (stage_ == Stage::TcpConnecting) {
            auto err = socket_.GetSocketError();
            if (!err) {
                return std::unexpected(err.error());
            }
            if (*err != 0) {
                return MakeError(ErrorCode::NetworkError,
                                 std::format("HTTP proxy TCP connect failed (err {})", *err));
            }
            auto req =
                EncodeHttpConnectRequest(remote_.ip.ToString(), remote_.port, username_, password_);
            if (!req) {
                return std::unexpected(req.error());
            }
            ctrl_tx_ = std::move(*req);
            stage_ = Stage::SendConnect;
        }

        if (stage_ == Stage::SendConnect) {
            auto done = PumpControlTx(Stage::RecvConnect);
            if (!done || !*done) {
                return done;
            }
        }

        if (stage_ == Stage::RecvConnect) {
            auto got = PumpControlRx();
            if (!got) {
                return std::unexpected(got.error());
            }
            auto parsed = ParseHttpConnectResponse(ctrl_rx_);
            if (!parsed) {
                return std::unexpected(parsed.error());
            }
            if (!parsed->has_value()) {
                return false;
            }
            ctrl_rx_.erase(ctrl_rx_.begin(),
                           ctrl_rx_.begin() + static_cast<std::ptrdiff_t>(**parsed));
            stage_ = Stage::Ready;
            return true;
        }
    }
    return stage_ == Stage::Ready;
}

Result<IoTransfer> HttpProxyTransport::Send(std::span<const std::byte> data) {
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

Result<IoTransfer> HttpProxyTransport::Recv(std::span<std::byte> buffer) {
    if (!ctrl_rx_.empty() && !buffer.empty()) {
        const std::size_t n = std::min(buffer.size(), ctrl_rx_.size());
        std::memcpy(buffer.data(), ctrl_rx_.data(), n);
        ctrl_rx_.erase(ctrl_rx_.begin(), ctrl_rx_.begin() + static_cast<std::ptrdiff_t>(n));
        if (rx_cipher_.has_value()) {
            rx_cipher_->ApplyInPlace(buffer.subspan(0, n));
        }
        return IoTransfer{.bytes = n, .would_block = false, .closed = false};
    }

    auto res = socket_.Recv(buffer);
    if (res.has_value() && res->bytes > 0 && rx_cipher_.has_value()) {
        rx_cipher_->ApplyInPlace(buffer.subspan(0, res->bytes));
    }
    return res;
}

void HttpProxyTransport::Close() noexcept {
    socket_.Close();
    stage_ = Stage::Closed;
}

} // namespace harbour
