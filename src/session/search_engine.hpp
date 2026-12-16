#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "crypto/error.hpp"

namespace harbour {
class Session;

struct TorznabCategory {
    std::uint32_t id{0};
    std::string name;
};

struct TorznabIndexerConfig {
    std::string id;
    std::string name;
    std::string url;
    std::string api_key;
    bool enabled{true};
    std::vector<TorznabCategory> categories;
    std::string last_status;
    bool has_api_key{false};
};

struct TorznabSearchResult {
    std::string title;
    std::string indexer_name;
    std::string indexer_id;
    std::string download_url;
    std::string magnet_url;
    std::string info_hash;
    std::string category;
    std::string published;
    std::uint64_t size_bytes{0};
    std::uint32_t seeders{0};
    std::uint32_t peers{0};
    double download_volume_factor{1.0};
    std::string id;
};

struct SearchSnapshot {
    std::vector<TorznabIndexerConfig> indexers;
    std::string active_query;
    std::string active_category;
    bool searching{false};
    std::string status;
    std::vector<TorznabSearchResult> results;
};

[[nodiscard]] Result<std::vector<TorznabSearchResult>>
ParseTorznabFeed(std::string_view xml, std::string_view indexer_id, std::string_view indexer_name);
[[nodiscard]] Result<std::vector<TorznabCategory>> ParseTorznabCaps(std::string_view xml);
[[nodiscard]] std::vector<TorznabSearchResult>
DeduplicateSearchResults(std::vector<TorznabSearchResult> results);
[[nodiscard]] std::vector<std::byte>
EncodeSearchIndexers(const std::vector<TorznabIndexerConfig>& indexers);
[[nodiscard]] Result<std::vector<TorznabIndexerConfig>>
DecodeSearchIndexers(std::span<const std::byte> data, std::size_t* failed_secret_count = nullptr);

class SearchEngine {
public:
    explicit SearchEngine(Session& session) : session_(session) {}
    ~SearchEngine() noexcept;
    SearchEngine(const SearchEngine&) = delete;
    SearchEngine& operator=(const SearchEngine&) = delete;
    SearchEngine(SearchEngine&&) = delete;
    SearchEngine& operator=(SearchEngine&&) = delete;

    void Start(std::filesystem::path state_dir);
    void Stop();
    [[nodiscard]] SearchSnapshot Snapshot() const;
    void UpsertSearchIndexer(TorznabIndexerConfig config);
    void RemoveSearchIndexer(std::string id);
    void TestSearchIndexer(std::string id);
    void StartTorznabSearch(std::string query, std::string category,
                            std::vector<std::string> indexer_ids);
    void ClearTorznabSearch();
    void DownloadSearchResult(std::string id, std::string category, bool paused);

private:
    struct Job {
        bool search;
        std::function<void(std::stop_token)> run;
    };
    void Worker(std::stop_token stop);
    void ResetSearchLocked();
    void SaveLocked();
    void FinishSearch(std::uint64_t generation, Result<std::vector<TorznabSearchResult>> rows);

    Session& session_;
    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    std::filesystem::path path_;
    SearchSnapshot state_;
    std::deque<Job> jobs_;
    std::uint64_t generation_{0};
    std::size_t pending_{0};
    std::size_t failures_{0};
    bool running_{false};
    bool dirty_{false};
    bool saving_{false};
    std::vector<std::jthread> workers_;
};
} // namespace harbour
