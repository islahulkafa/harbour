#include "platform/thread_pool.hpp"

#include <algorithm>

namespace harbour {

ThreadPool::ThreadPool(std::size_t thread_count) {
    const std::size_t count = std::max<std::size_t>(1U, thread_count);
    workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        workers_.emplace_back([this](std::stop_token token) { WorkerLoop(token); });
    }
}

ThreadPool::~ThreadPool() noexcept {
    Shutdown();
}

void ThreadPool::Shutdown() noexcept {
    stop_source_.request_stop();
    cv_.notify_all();
    workers_.clear();
}

void ThreadPool::WorkerLoop(std::stop_token stop_token) {
    const auto pool_stop = stop_source_.get_token();
    while (!stop_token.stop_requested() && !pool_stop.stop_requested()) {
        std::move_only_function<void()> task;
        {
            std::unique_lock lock(queue_mutex_);
            cv_.wait(lock, [this, &stop_token, &pool_stop] {
                return stop_token.stop_requested() || pool_stop.stop_requested() || !tasks_.empty();
            });

            if ((stop_token.stop_requested() || pool_stop.stop_requested()) && tasks_.empty()) {
                return;
            }
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop();
            }
        }
        if (task) {
            task();
        }
    }
}

} // namespace harbour
