#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

#include "crypto/error.hpp"
#include "platform/socket.hpp"

namespace harbour {

enum class PollEvents : std::uint8_t {
    None = 0,
    Read = 1U << 0U,
    Write = 1U << 1U,
    Error = 1U << 2U,
    HangUp = 1U << 3U
};

[[nodiscard]] constexpr PollEvents operator|(PollEvents a, PollEvents b) noexcept {
    return static_cast<PollEvents>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

[[nodiscard]] constexpr PollEvents operator&(PollEvents a, PollEvents b) noexcept {
    return static_cast<PollEvents>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}

[[nodiscard]] constexpr bool HasEvent(PollEvents mask, PollEvents flag) noexcept {
    return (mask & flag) != PollEvents::None;
}

struct ReadyEvent {
    NativeSocketHandle handle{kInvalidSocket};
    PollEvents events{PollEvents::None};
};

class Poller {
public:
    Poller() = default;
    ~Poller() = default;

    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;
    Poller(Poller&&) noexcept = default;
    Poller& operator=(Poller&&) noexcept = default;

    [[nodiscard]] static Result<Poller> Create();

    [[nodiscard]] Result<void> Add(NativeSocketHandle handle, PollEvents interest);
    [[nodiscard]] Result<void> Update(NativeSocketHandle handle, PollEvents interest);
    [[nodiscard]] Result<void> Remove(NativeSocketHandle handle);

    [[nodiscard]] Result<std::vector<ReadyEvent>> Poll(std::chrono::milliseconds timeout);
    void WakeUp() noexcept;

private:
    struct Entry {
        NativeSocketHandle handle{kInvalidSocket};
        PollEvents interest{PollEvents::None};
    };

    NativeSocket wakeup_rx_;
    NativeSocket wakeup_tx_;
    Endpoint wakeup_ep_;
    std::vector<Entry> entries_;
    std::unique_ptr<std::atomic<bool>> wake_pending_{
        std::make_unique<std::atomic<bool>>(false)
    };
};

} // namespace harbour
