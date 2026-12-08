#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "platform/thread_pool.hpp"
#include "session/settings.hpp"
#include "session/snapshot.hpp"

namespace harbour {

class BandwidthScheduler {
public:
    void Configure(const AltSpeedSettings& settings) noexcept;
    void SetManualOverride(bool enabled) noexcept;
    [[nodiscard]] bool Evaluate(std::chrono::system_clock::time_point now) noexcept;
    [[nodiscard]] bool IsAltSpeedActive() const noexcept { return active_; }

    [[nodiscard]] static bool IsScheduleActive(const AltSpeedSettings& cfg, int weekday_0_sun,
                                               int minute_of_day) noexcept;

private:
    AltSpeedSettings settings_{};
    bool active_{false};
    bool manual_override_{false};
    bool last_scheduled_{false};
    bool has_last_scheduled_{false};
};

class WatchFolderScanner {
public:
    using AddTorrentFn = std::function<bool(const std::vector<std::byte>& bytes,
                                            std::filesystem::path save_path, std::string category)>;

    [[nodiscard]] static std::size_t ScanOnce(const std::vector<WatchFolderConfig>& folders,
                                              const AddTorrentFn& add_fn);
};

class CompletionCommandRunner {
public:
    CompletionCommandRunner();
    ~CompletionCommandRunner() noexcept;

    CompletionCommandRunner(const CompletionCommandRunner&) = delete;
    CompletionCommandRunner& operator=(const CompletionCommandRunner&) = delete;
    CompletionCommandRunner(CompletionCommandRunner&&) = delete;
    CompletionCommandRunner& operator=(CompletionCommandRunner&&) = delete;

    void RequestStop() noexcept { stop_requested_.store(true, std::memory_order_relaxed); }
    void RunAsync(std::string command_template, const CompletionNotice& notice);

    [[nodiscard]] static std::string ExpandCommandTemplate(std::string_view tmpl,
                                                           const CompletionNotice& notice);

private:
    std::atomic<bool> stop_requested_{false};
    ThreadPool pool_;
};

} // namespace harbour
