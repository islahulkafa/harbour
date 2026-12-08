#include "peer/socks5_transport.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

#include "net/socks5.hpp"

namespace harbour {

Socks5Transport::Socks5Transport(
    NativeSocket socket,
    Endpoint remote,
    bool tcp_connected,
    std::string username,
    std::string password
)
    : socket_(std::move(socket)),
      remote_(remote),
      username_(std::move(username)),
      password_(std::move(password)),
      stage_(tcp_connected ? Stage::SendGreeting : Stage::TcpConnecting) {
    if (tcp_connected) {
        const bool has_creds = !username_.empty() || !password_.empty();
        ctrl_tx_ = EncodeSocks5Greeting(has_creds);
    }
}

Result<Socks5Transport> Socks5Transport::ConnectNonBlocking(
    const ProxySettings& proxy,
    const Endpoint& remote
) {
    if (!proxy.enabled || proxy.host.empty() || proxy.port == 0U) {
        return MakeError(ErrorCode::InvalidArgument, "SOCKS5 proxy is not configured");
    }
    auto endpoints = ResolveHost(proxy.host, proxy.port);
    if (!endpoints || endpoints->empty()) {
        return MakeError(ErrorCode::NetworkError, "Failed to resolve SOCKS5 proxy host");
    }
    const Endpoint& proxy_ep = (*endpoints)[0];
    auto sock = NativeSocket::CreateTcp(proxy_ep.ip.IsV6());
    if (!sock) {
        return std::unexpected(sock.error());
    }
    if (auto nb = sock->SetNonBlocking(true); !nb) {
        return std::unexpected(nb.error());
    }
    auto conn = sock->Connect(proxy_ep);
    if (!conn) {
        return std::unexpected(conn.error());
    }
    return Socks5Transport(
        std::move(*sock),
        remote,
        *conn,
        proxy.username,
        proxy.password
    );
}

NativeSocketHandle Socks5Transport::NativeHandle() const noexcept {
    return socket_.NativeHandle();
}

PollEvents Socks5Transport::ConnectingPollEvents() const noexcept {
    switch (stage_) {
        case Stage::TcpConnecting:
        case Stage::SendGreeting:
        case Stage::SendAuth:
        case Stage::SendConnect:
            return PollEvents::Write;
        case Stage::RecvGreeting:
        case Stage::RecvAuth:
        case Stage::RecvConnect:
            return PollEvents::Read;
        case Stage::Ready:
        case Stage::Closed:
            return PollEvents::None;
    }
    return PollEvents::Write;
}

void Socks5Transport::EnableEncryption(Rc4Cipher tx_cipher, Rc4Cipher rx_cipher) noexcept {
    tx_cipher_ = tx_cipher;
    rx_cipher_ = rx_cipher;
}

Result<bool> Socks5Transport::PumpControlTx(Stage next_stage) {
    while (!ctrl_tx_.empty()) {
        auto sent = socket_.Send(ctrl_tx_);
        if (!sent) {
            return std::unexpected(sent.error());
        }
        if (sent->bytes > 0) {
            ctrl_tx_.erase(
                ctrl_tx_.begin(),
                ctrl_tx_.begin() + static_cast<std::ptrdiff_t>(sent->bytes)
            );
        }
        if (sent->would_block || sent->bytes == 0U) {
            return false;
        }
    }
    stage_ = next_stage;
    return true;
}

Result<bool> Socks5Transport::PumpControlRx() {
    std::array<std::byte, 512> tmp{};
    auto rec = socket_.Recv(tmp);
    if (!rec) {
        return std::unexpected(rec.error());
    }
    if (rec->bytes > 0) {
        ctrl_rx_.insert(
            ctrl_rx_.end(),
            tmp.begin(),
            tmp.begin() + static_cast<std::ptrdiff_t>(rec->bytes)
        );
    }
    if (rec->closed && rec->bytes == 0U) {
        return MakeError(ErrorCode::NetworkError, "SOCKS5 proxy closed connection during handshake");
    }
    return rec->bytes > 0U;
}

Result<bool> Socks5Transport::StepConnect() {
    while (stage_ != Stage::Ready && stage_ != Stage::Closed) {
        if (stage_ == Stage::TcpConnecting) {
            auto err = socket_.GetSocketError();
            if (!err) {
                return std::unexpected(err.error());
            }
            if (*err != 0) {
                return MakeError(
                    ErrorCode::NetworkError,
                    std::format("SOCKS5 TCP connect failed (err {})", *err)
                );
            }
            const bool has_creds = !username_.empty() || !password_.empty();
            ctrl_tx_ = EncodeSocks5Greeting(has_creds);
            stage_ = Stage::SendGreeting;
        }

        if (stage_ == Stage::SendGreeting) {
            auto done = PumpControlTx(Stage::RecvGreeting);
            if (!done || !*done) {
                return done;
            }
        }

        if (stage_ == Stage::RecvGreeting) {
            auto got = PumpControlRx();
            if (!got) {
                return std::unexpected(got.error());
            }
            std::size_t consumed = 0;
            auto sel = ParseSocks5MethodSelection(ctrl_rx_, consumed);
            if (!sel) {
                return std::unexpected(sel.error());
            }
            if (!sel->has_value()) {
                return false;
            }
            ctrl_rx_.erase(
                ctrl_rx_.begin(),
                ctrl_rx_.begin() + static_cast<std::ptrdiff_t>(consumed)
            );
            const std::uint8_t method = **sel;
            if (method == 0x02U) {
                if (username_.empty() && password_.empty()) {
                    return MakeError(
                        ErrorCode::PermissionDenied,
                        "SOCKS5 proxy requires credentials"
                    );
                }
                auto auth = EncodeSocks5UserPassAuth(username_, password_);
                if (!auth) {
                    return std::unexpected(auth.error());
                }
                ctrl_tx_ = std::move(*auth);
                stage_ = Stage::SendAuth;
            } else if (method == 0x00U) {
                auto req = EncodeSocks5ConnectRequest(remote_.ip.ToString(), remote_.port, false);
                if (!req) {
                    return std::unexpected(req.error());
                }
                ctrl_tx_ = std::move(*req);
                stage_ = Stage::SendConnect;
            } else {
                return MakeError(
                    ErrorCode::ProtocolError,
                    "SOCKS5 proxy selected unsupported auth method"
                );
            }
        }

        if (stage_ == Stage::SendAuth) {
            auto done = PumpControlTx(Stage::RecvAuth);
            if (!done || !*done) {
                return done;
            }
        }

        if (stage_ == Stage::RecvAuth) {
            auto got = PumpControlRx();
            if (!got) {
                return std::unexpected(got.error());
            }
            std::size_t consumed = 0;
            auto ok = ParseSocks5UserPassReply(ctrl_rx_, consumed);
            if (!ok) {
                return std::unexpected(ok.error());
            }
            if (!*ok) {
                return false;
            }
            ctrl_rx_.erase(
                ctrl_rx_.begin(),
                ctrl_rx_.begin() + static_cast<std::ptrdiff_t>(consumed)
            );
            auto req = EncodeSocks5ConnectRequest(remote_.ip.ToString(), remote_.port, false);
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
            std::size_t consumed = 0;
            auto ok = ParseSocks5ConnectReply(ctrl_rx_, consumed);
            if (!ok) {
                return std::unexpected(ok.error());
            }
            if (!*ok) {
                return false;
            }
            ctrl_rx_.erase(
                ctrl_rx_.begin(),
                ctrl_rx_.begin() + static_cast<std::ptrdiff_t>(consumed)
            );
            stage_ = Stage::Ready;
            return true;
        }
    }
    return stage_ == Stage::Ready;
}

Result<IoTransfer> Socks5Transport::Send(std::span<const std::byte> data) {
    if (!tx_cipher_.has_value()) {
        return socket_.Send(data);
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
        auto res = socket_.Send(encrypted_scratch_);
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

Result<IoTransfer> Socks5Transport::Recv(std::span<std::byte> buffer) {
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

void Socks5Transport::Close() noexcept {
    socket_.Close();
    stage_ = Stage::Closed;
}

} // namespace harbour
