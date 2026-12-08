#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace harbour {

enum class LogLevel : std::uint8_t { Info = 0, Warning = 1, Error = 2 };

enum class LogCategory : std::uint8_t {
    Session = 0,
    Torrent = 1,
    Tracker = 2,
    Network = 3,
    Automation = 4
};

struct LogEntry {
    std::uint64_t seq{0};
    std::int64_t timestamp_sec{0};
    LogLevel level{LogLevel::Info};
    LogCategory category{LogCategory::Session};
    std::string message;
};

class SessionLog {
public:
    static constexpr std::size_t kDefaultCapacity = 1000;

    explicit SessionLog(std::size_t capacity = kDefaultCapacity) noexcept;

    void Append(LogLevel level, LogCategory category, std::string message);
    [[nodiscard]] std::vector<LogEntry> Entries() const;
    [[nodiscard]] std::uint64_t Generation() const noexcept;
    void Clear();

private:
    std::size_t capacity_{kDefaultCapacity};
    mutable std::mutex mutex_;
    std::deque<LogEntry> entries_;
    std::uint64_t next_seq_{1};
    std::uint64_t generation_{1};
};

} // namespace harbour
