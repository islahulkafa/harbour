#include "session/session_log.hpp"

#include <algorithm>
#include <chrono>

namespace harbour {

SessionLog::SessionLog(std::size_t capacity) noexcept
    : capacity_(std::max<std::size_t>(1U, capacity)) {}

void SessionLog::Append(LogLevel level, LogCategory category, std::string message) {
    const auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();

    std::scoped_lock lock(mutex_);
    if (entries_.size() >= capacity_) {
        entries_.pop_front();
    }
    entries_.push_back(LogEntry{next_seq_++, now_sec, level, category, std::move(message)});
    ++generation_;
}

std::vector<LogEntry> SessionLog::Entries() const {
    std::scoped_lock lock(mutex_);
    return {entries_.begin(), entries_.end()};
}

std::uint64_t SessionLog::Generation() const noexcept {
    std::scoped_lock lock(mutex_);
    return generation_;
}

void SessionLog::Clear() {
    std::scoped_lock lock(mutex_);
    entries_.clear();
    ++generation_;
}

} // namespace harbour
