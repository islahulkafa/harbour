#include "platform/poller.hpp"

#include <algorithm>
#include <array>
#include <format>

#ifdef _WIN32
#include <winsock2.h>
#endif

namespace harbour {

Result<Poller> Poller::Create() {
    auto rx = NativeSocket::CreateUdp(false);
    if (!rx) {
        return std::unexpected(rx.error());
    }
    if (auto res = rx->SetNonBlocking(true); !res) {
        return std::unexpected(res.error());
    }
    if (auto res = rx->Bind(Endpoint{IpAddress::LoopbackV4(), 0}); !res) {
        return std::unexpected(res.error());
    }
    auto ep = rx->LocalEndpoint();
    if (!ep) {
        return std::unexpected(ep.error());
    }

    auto tx = NativeSocket::CreateUdp(false);
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (auto res = tx->SetNonBlocking(true); !res) {
        return std::unexpected(res.error());
    }

    Poller poller;
    poller.wakeup_rx_ = std::move(*rx);
    poller.wakeup_tx_ = std::move(*tx);
    poller.wakeup_ep_ = *ep;
    return poller;
}

Result<void> Poller::Add(NativeSocketHandle handle, PollEvents interest) {
    if (handle == kInvalidSocket) {
        return MakeError(ErrorCode::InvalidArgument, "Cannot add invalid socket to Poller");
    }
    for (const auto& entry : entries_) {
        if (entry.handle == handle) {
            return Update(handle, interest);
        }
    }
    entries_.push_back(Entry{handle, interest});
    return {};
}

Result<void> Poller::Update(NativeSocketHandle handle, PollEvents interest) {
    for (auto& entry : entries_) {
        if (entry.handle == handle) {
            entry.interest = interest;
            return {};
        }
    }
    return MakeError(ErrorCode::NotFound, "Socket handle not registered in Poller");
}

Result<void> Poller::Remove(NativeSocketHandle handle) {
    std::erase_if(entries_, [handle](const Entry& entry) { return entry.handle == handle; });
    return {};
}

Result<std::vector<ReadyEvent>> Poller::Poll(std::chrono::milliseconds timeout) {
    std::vector<WSAPOLLFD> fds;
    fds.reserve(entries_.size() + 1U);

    WSAPOLLFD wake_fd{};
    wake_fd.fd = static_cast<SOCKET>(wakeup_rx_.NativeHandle());
    wake_fd.events = POLLRDNORM;
    fds.push_back(wake_fd);

    for (const auto& entry : entries_) {
        WSAPOLLFD fd{};
        fd.fd = static_cast<SOCKET>(entry.handle);
        if (HasEvent(entry.interest, PollEvents::Read)) {
            fd.events |= POLLRDNORM;
        }
        if (HasEvent(entry.interest, PollEvents::Write)) {
            fd.events |= POLLWRNORM;
        }
        fds.push_back(fd);
    }

    const int rc = WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), static_cast<INT>(timeout.count()));
    if (rc == SOCKET_ERROR) {
        return MakeError(
            ErrorCode::NetworkError,
            std::format("WSAPoll failed (WSA {})", WSAGetLastError())
        );
    }

    if ((fds[0].revents & POLLRDNORM) != 0) {
        std::array<std::byte, 64> drain{};
        while (true) {
            auto drained = wakeup_rx_.RecvFrom(drain);
            if (!drained || !drained->has_value()) {
                break;
            }
        }
        wake_pending_->store(false, std::memory_order_release);
    }

    std::vector<ReadyEvent> ready;
    if (rc == 0) {
        return ready;
    }

    for (std::size_t i = 1U; i < fds.size(); ++i) {
        const SHORT rev = fds[i].revents;
        if (rev == 0) {
            continue;
        }
        PollEvents ev = PollEvents::None;
        if ((rev & (POLLRDNORM | POLLRDBAND)) != 0) {
            ev = ev | PollEvents::Read;
        }
        if ((rev & POLLWRNORM) != 0) {
            ev = ev | PollEvents::Write;
        }
        if ((rev & (POLLERR | POLLNVAL)) != 0) {
            ev = ev | PollEvents::Error;
        }
        if ((rev & POLLHUP) != 0) {
            ev = ev | PollEvents::HangUp;
        }
        if (ev != PollEvents::None) {
            ready.push_back(ReadyEvent{static_cast<NativeSocketHandle>(fds[i].fd), ev});
        }
    }
    return ready;
}

void Poller::WakeUp() noexcept {
    if (!wake_pending_ || wake_pending_->exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    const std::array<std::byte, 1> byte{std::byte{1}};
    (void)wakeup_tx_.SendTo(byte, wakeup_ep_);
}

} // namespace harbour
