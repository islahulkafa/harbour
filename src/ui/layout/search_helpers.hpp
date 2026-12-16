#pragma once

#include "session/search_engine.hpp"
#include "tracker/url.hpp"
#include "ui/layout/desktop_helpers.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harbour {

enum class SearchSortColumn { Seeders, Size, Title, Indexer };

[[nodiscard]] inline std::vector<std::size_t>
FilterAndSortSearchResults(std::span<const TorznabSearchResult> rows, std::string_view filter,
                           SearchSortColumn sort = SearchSortColumn::Seeders,
                           bool ascending = false) {
    std::vector<std::size_t> order;
    order.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (filter.empty() || ContainsAsciiCaseInsensitive(row.title, filter) ||
            ContainsAsciiCaseInsensitive(row.indexer_name, filter) ||
            ContainsAsciiCaseInsensitive(row.category, filter)) {
            order.push_back(i);
        }
    }
    std::ranges::stable_sort(order, [&](std::size_t i, std::size_t j) {
        const auto& a = rows[ascending ? i : j];
        const auto& b = rows[ascending ? j : i];
        switch (sort) {
        case SearchSortColumn::Seeders:
            return a.seeders < b.seeders;
        case SearchSortColumn::Size:
            return a.size_bytes < b.size_bytes;
        case SearchSortColumn::Title:
            return CompareAsciiCaseInsensitive(a.title, b.title) < 0;
        case SearchSortColumn::Indexer:
            return CompareAsciiCaseInsensitive(a.indexer_name, b.indexer_name) < 0;
        }
        return false;
    });
    return order;
}

[[nodiscard]] inline std::string BuildMagnetUriFromSearchResult(const TorznabSearchResult& row) {
    const auto& hash = row.info_hash;
    if ((hash.size() != 40 && hash.size() != 64) ||
        hash.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        return {};
    }
    std::string uri = hash.size() == 40 ? "magnet:?xt=urn:btih:" : "magnet:?xt=urn:btmh:1220";
    for (unsigned char c : hash) {
        uri += static_cast<char>(std::tolower(c));
    }
    if (!row.title.empty()) {
        uri += "&dn=" + PercentEncodeString(row.title);
    }
    return uri;
}

} // namespace harbour
