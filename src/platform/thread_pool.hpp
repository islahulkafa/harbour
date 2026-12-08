#pragma once

#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace harbour {

class ThreadPool {
public:
    explicit ThreadPool(std::size_t thread_count = std::thread::hardware_concurrency());
    ~ThreadPool() noexcept;

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

    template <typename F, typename... Args>
    requires std::invocable<F, Args...>
    auto Enqueue(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<F, Args...>> {
        using ReturnType = std::invoke_result_t<F, Args...>;

        auto task = std::make_shared<std::packaged_task<ReturnType()>>(
            [func = std::forward<F>(f), ... bound_args = std::forward<Args>(args)]() mutable {
                return std::invoke(func, std::forward<Args>(bound_args)...);
            }
        );

        std::future<ReturnType> res = task->get_future();
        {
            std::unique_lock lock(queue_mutex_);
            if (stop_source_.stop_requested()) {
                throw std::runtime_error("Cannot enqueue task on stopped ThreadPool");
            }
            tasks_.emplace([task]() { (*task)(); });
        }
        cv_.notify_one();
        return res;
    }

    void Shutdown() noexcept;

private:
    void WorkerLoop(std::stop_token stop_token);

    std::vector<std::jthread> workers_;
    std::queue<std::move_only_function<void()>> tasks_;
    std::mutex queue_mutex_;
    std::condition_variable cv_;
    std::stop_source stop_source_;
};

} // namespace harbour
