#include "session/rss_engine.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <regex>

#include "bencode/bencode.hpp"
#include "core/rust_ffi.hpp"
#include "tracker/http_client.hpp"
#include "tracker/url.hpp"

namespace harbour {

namespace {

[[nodiscard]] std::string_view TrimSv(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

[[nodiscard]] bool ContainsCaseInsensitive(std::string_view haystack,
                                           std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    const auto it = std::search(
        haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    return it != haystack.end();
}

[[nodiscard]] bool IsDigits(std::string_view sv) noexcept {
    if (sv.empty()) {
        return false;
    }
    for (char c : sv) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

void CapVector(std::vector<std::string>& vec, std::size_t max_size) {
    if (vec.size() > max_size) {
        vec.erase(vec.begin(), vec.begin() + static_cast<std::ptrdiff_t>(vec.size() - max_size));
    }
}

} // namespace

Result<RssParsedFeed> ParseRssFeedXml(std::string_view xml) {
    ffi::ScopedRssFeed raw;
    ffi::ScopedFfiBytes err;
    const auto* ptr = xml.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(xml.data());
    const auto status = harbour_rs_rss_parse_xml(ptr, xml.size(), &raw.raw, &err.raw);
    if (status != HARBOUR_FFI_OK) {
        return ffi::MakeFfiError(status, err);
    }

    RssParsedFeed feed;
    feed.title = ffi::FfiBytesToString(raw.raw.title);
    feed.articles.reserve(raw.raw.articles_len);
    for (std::size_t i = 0; i < raw.raw.articles_len; ++i) {
        const auto& a = raw.raw.articles[i];
        RssArticle art;
        art.guid = ffi::FfiBytesToString(a.guid);
        art.title = ffi::FfiBytesToString(a.title);
        art.torrent_url = ffi::FfiBytesToString(a.torrent_url);
        art.published = ffi::FfiBytesToString(a.published);
        art.size_bytes = a.size_bytes;
        feed.articles.push_back(std::move(art));
    }
    return feed;
}

std::optional<std::string> ExtractEpisodeId(std::string_view title) {
    const std::string lower = ToLowerAscii(title);

    // SxxEyy (e.g., S01E02, s1e02)
    for (std::size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] != 's') {
            continue;
        }
        if (i > 0U && std::isalnum(static_cast<unsigned char>(lower[i - 1U]))) {
            continue;
        }
        std::size_t p = i + 1U;
        while (p < lower.size() && std::isdigit(static_cast<unsigned char>(lower[p]))) {
            ++p;
        }
        if (p == i + 1U || p >= lower.size() || lower[p] != 'e') {
            continue;
        }
        const std::size_t e_start = p + 1U;
        std::size_t e_end = e_start;
        while (e_end < lower.size() && std::isdigit(static_cast<unsigned char>(lower[e_end]))) {
            ++e_end;
        }
        if (e_end == e_start) {
            continue;
        }
        int season = 0;
        int episode = 0;
        (void)std::from_chars(lower.data() + i + 1U, lower.data() + p, season);
        (void)std::from_chars(lower.data() + e_start, lower.data() + e_end, episode);
        return std::format("S{:02d}E{:02d}", season, episode);
    }

    // SxEE (e.g., 1x02)
    for (std::size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] != 'x' || i == 0U ||
            !std::isdigit(static_cast<unsigned char>(lower[i - 1U]))) {
            continue;
        }
        std::size_t s_start = i;
        while (s_start > 0U && std::isdigit(static_cast<unsigned char>(lower[s_start - 1U]))) {
            --s_start;
        }
        if (s_start > 0U && std::isalnum(static_cast<unsigned char>(lower[s_start - 1U]))) {
            continue;
        }
        std::size_t e_start = i + 1U;
        std::size_t e_end = e_start;
        while (e_end < lower.size() && std::isdigit(static_cast<unsigned char>(lower[e_end]))) {
            ++e_end;
        }
        if (e_end == e_start ||
            (e_end < lower.size() && std::isalnum(static_cast<unsigned char>(lower[e_end])))) {
            continue;
        }
        int season = 0;
        int episode = 0;
        (void)std::from_chars(lower.data() + s_start, lower.data() + i, season);
        (void)std::from_chars(lower.data() + e_start, lower.data() + e_end, episode);
        return std::format("S{:02d}E{:02d}", season, episode);
    }

    // YYYY-MM-DD or YYYY.MM.DD
    for (std::size_t i = 0; i + 10U <= lower.size(); ++i) {
        const char sep = lower[i + 4U];
        if ((sep == '-' || sep == '.') && lower[i + 7U] == sep &&
            IsDigits(std::string_view(lower).substr(i, 4U)) &&
            IsDigits(std::string_view(lower).substr(i + 5U, 2U)) &&
            IsDigits(std::string_view(lower).substr(i + 8U, 2U))) {
            return std::format("{}-{}-{}", std::string_view(lower).substr(i, 4U),
                               std::string_view(lower).substr(i + 5U, 2U),
                               std::string_view(lower).substr(i + 8U, 2U));
        }
    }

    return std::nullopt;
}

bool MatchesRssRule(const RssRule& rule, std::string_view feed_url, const RssArticle& article) {
    if (!rule.enabled || article.torrent_url.empty()) {
        return false;
    }
    if (!rule.feed_url.empty() && rule.feed_url != feed_url) {
        return false;
    }

    if (rule.use_regex) {
        try {
            if (!rule.must_contain.empty()) {
                const std::regex re(rule.must_contain, std::regex::ECMAScript | std::regex::icase);
                if (!std::regex_search(article.title, re)) {
                    return false;
                }
            }
            if (!rule.must_not_contain.empty()) {
                const std::regex re_not(rule.must_not_contain,
                                        std::regex::ECMAScript | std::regex::icase);
                if (std::regex_search(article.title, re_not)) {
                    return false;
                }
            }
        } catch (const std::regex_error&) {
            return false;
        }
    } else {
        if (!rule.must_contain.empty() &&
            !ContainsCaseInsensitive(article.title, rule.must_contain)) {
            return false;
        }
        if (!rule.must_not_contain.empty() &&
            ContainsCaseInsensitive(article.title, rule.must_not_contain)) {
            return false;
        }
    }

    if (rule.smart_episode_filter) {
        if (const auto ep = ExtractEpisodeId(article.title); ep.has_value()) {
            if (std::ranges::find(rule.downloaded_episodes, *ep) !=
                rule.downloaded_episodes.end()) {
                return false;
            }
        }
    }

    return true;
}

RssRulePreviewResult EvaluateRssRulePreview(const RssRule& draft,
                                            std::span<const RssFeedSnapshot> feeds) {
    RssRulePreviewResult res;
    if (draft.use_regex) {
        try {
            if (!draft.must_contain.empty()) {
                (void)std::regex(draft.must_contain, std::regex::ECMAScript | std::regex::icase);
            }
            if (!draft.must_not_contain.empty()) {
                (void)std::regex(draft.must_not_contain,
                                 std::regex::ECMAScript | std::regex::icase);
            }
        } catch (const std::regex_error& ex) {
            res.regex_error = ex.what();
            return res;
        }
    }
    RssRule effective = draft;
    effective.enabled = true;
    for (const auto& feed : feeds) {
        if (!effective.feed_url.empty() && effective.feed_url != feed.url) {
            continue;
        }
        const std::string& fname = feed.name.empty() ? feed.url : feed.name;
        for (const auto& art : feed.articles) {
            ++res.total_evaluated;
            if (MatchesRssRule(effective, feed.url, art)) {
                res.matches.push_back(RssRulePreviewMatch{fname, art.title, art.downloaded});
            }
        }
    }
    return res;
}

std::vector<std::byte> EncodeRssState(const RssPersistedState& state) {
    BencodeList feeds_list;
    for (const auto& f : state.feeds) {
        if (f.url.empty()) {
            continue;
        }
        BencodeDict fd;
        fd.emplace("url", BencodeValue{f.url});
        fd.emplace("name", BencodeValue{f.name});
        fd.emplace("refresh_min", BencodeValue{static_cast<std::int64_t>(f.refresh_minutes)});
        fd.emplace("enabled", BencodeValue{std::int64_t{f.enabled ? 1 : 0}});
        BencodeList guids;
        std::vector<std::string> trimmed = f.seen_guids;
        CapVector(trimmed, 500U);
        for (const auto& g : trimmed) {
            if (!g.empty()) {
                guids.emplace_back(g);
            }
        }
        fd.emplace("seen_guids", BencodeValue{std::move(guids)});
        feeds_list.emplace_back(std::move(fd));
    }

    BencodeList rules_list;
    for (const auto& r : state.rules) {
        if (r.name.empty()) {
            continue;
        }
        BencodeDict rd;
        rd.emplace("name", BencodeValue{r.name});
        rd.emplace("enabled", BencodeValue{std::int64_t{r.enabled ? 1 : 0}});
        rd.emplace("feed_url", BencodeValue{r.feed_url});
        rd.emplace("must_contain", BencodeValue{r.must_contain});
        rd.emplace("must_not_contain", BencodeValue{r.must_not_contain});
        rd.emplace("use_regex", BencodeValue{std::int64_t{r.use_regex ? 1 : 0}});
        rd.emplace("smart_ep", BencodeValue{std::int64_t{r.smart_episode_filter ? 1 : 0}});
        rd.emplace("category", BencodeValue{r.category});
        rd.emplace("save_path", BencodeValue{r.save_path});
        rd.emplace("add_paused", BencodeValue{std::int64_t{r.add_paused ? 1 : 0}});
        BencodeList eps;
        std::vector<std::string> trimmed_eps = r.downloaded_episodes;
        CapVector(trimmed_eps, 500U);
        for (const auto& ep : trimmed_eps) {
            if (!ep.empty()) {
                eps.emplace_back(ep);
            }
        }
        rd.emplace("episodes", BencodeValue{std::move(eps)});
        rules_list.emplace_back(std::move(rd));
    }

    BencodeDict root;
    root.emplace("feeds", BencodeValue{std::move(feeds_list)});
    root.emplace("rules", BencodeValue{std::move(rules_list)});
    return EncodeBencode(BencodeValue{std::move(root)});
}

Result<RssPersistedState> DecodeRssState(std::span<const std::byte> data) {
    auto decoded = DecodeBencode(data);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    const auto* dict = decoded->AsDict();
    if (dict == nullptr) {
        return MakeError(ErrorCode::ParseError, "RSS state must be a Bencode dictionary");
    }

    RssPersistedState out;
    if (const auto fit = dict->find("feeds"); fit != dict->end() && fit->second.IsList()) {
        for (const auto& elem : *fit->second.AsList()) {
            const auto* fd = elem.AsDict();
            if (fd == nullptr) {
                continue;
            }
            RssFeedConfig f;
            if (const auto it = fd->find("url"); it != fd->end() && it->second.IsBytes()) {
                f.url = *it->second.AsBytes();
            }
            if (f.url.empty()) {
                continue;
            }
            if (const auto it = fd->find("name"); it != fd->end() && it->second.IsBytes()) {
                f.name = *it->second.AsBytes();
            }
            if (const auto it = fd->find("refresh_min"); it != fd->end() && it->second.IsInt()) {
                f.refresh_minutes =
                    static_cast<std::uint32_t>(std::max<std::int64_t>(1, *it->second.AsInt()));
            }
            if (const auto it = fd->find("enabled"); it != fd->end() && it->second.IsInt()) {
                f.enabled = (*it->second.AsInt() != 0);
            }
            if (const auto it = fd->find("seen_guids"); it != fd->end() && it->second.IsList()) {
                for (const auto& g : *it->second.AsList()) {
                    if (const auto* gs = g.AsBytes(); gs != nullptr && !gs->empty()) {
                        f.seen_guids.push_back(*gs);
                    }
                }
            }
            out.feeds.push_back(std::move(f));
        }
    }

    if (const auto rit = dict->find("rules"); rit != dict->end() && rit->second.IsList()) {
        for (const auto& elem : *rit->second.AsList()) {
            const auto* rd = elem.AsDict();
            if (rd == nullptr) {
                continue;
            }
            RssRule r;
            if (const auto it = rd->find("name"); it != rd->end() && it->second.IsBytes()) {
                r.name = *it->second.AsBytes();
            }
            if (r.name.empty()) {
                continue;
            }
            if (const auto it = rd->find("enabled"); it != rd->end() && it->second.IsInt()) {
                r.enabled = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("feed_url"); it != rd->end() && it->second.IsBytes()) {
                r.feed_url = *it->second.AsBytes();
            }
            if (const auto it = rd->find("must_contain"); it != rd->end() && it->second.IsBytes()) {
                r.must_contain = *it->second.AsBytes();
            }
            if (const auto it = rd->find("must_not_contain");
                it != rd->end() && it->second.IsBytes()) {
                r.must_not_contain = *it->second.AsBytes();
            }
            if (const auto it = rd->find("use_regex"); it != rd->end() && it->second.IsInt()) {
                r.use_regex = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("smart_ep"); it != rd->end() && it->second.IsInt()) {
                r.smart_episode_filter = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("category"); it != rd->end() && it->second.IsBytes()) {
                r.category = *it->second.AsBytes();
            }
            if (const auto it = rd->find("save_path"); it != rd->end() && it->second.IsBytes()) {
                r.save_path = *it->second.AsBytes();
            }
            if (const auto it = rd->find("add_paused"); it != rd->end() && it->second.IsInt()) {
                r.add_paused = (*it->second.AsInt() != 0);
            }
            if (const auto it = rd->find("episodes"); it != rd->end() && it->second.IsList()) {
                for (const auto& ep : *it->second.AsList()) {
                    if (const auto* es = ep.AsBytes(); es != nullptr && !es->empty()) {
                        r.downloaded_episodes.push_back(*es);
                    }
                }
            }
            out.rules.push_back(std::move(r));
        }
    }

    return out;
}

RssManager::RssManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(4U) {}

RssManager::~RssManager() noexcept {
    RequestStop();
    pool_.Shutdown();
}

void RssManager::UpdateNetworkConfig(ProxySettings proxy, std::shared_ptr<const IpFilter> ip_filter,
                                     bool filter_trackers, BindConfig bind_cfg) {
    std::scoped_lock lock(config_mutex_);
    proxy_ = std::move(proxy);
    ip_filter_ = std::move(ip_filter);
    filter_trackers_ = filter_trackers;
    bind_cfg_ = std::move(bind_cfg);
}

void RssManager::RequestFeedFetch(std::string feed_url, std::chrono::milliseconds timeout) {
    if (feed_url.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
    }

    pool_.Enqueue([this, url = std::move(feed_url), timeout, stop_flag = stop_flag_,
                   proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy, bind_cfg = bind_copy]() mutable {
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        Result<RssParsedFeed> parsed = MakeError(ErrorCode::NetworkError, "RSS fetch aborted");
        if (bind_cfg.IsBlocked()) {
            parsed = MakeError(ErrorCode::NetworkError, "RSS halted by interface kill-switch");
        } else {
            const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
            const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
            const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
            auto resp = HttpClient::Get(url, timeout, 3, p_ptr, f_ptr, b_ptr);
            if (!resp) {
                parsed = std::unexpected(resp.error());
            } else if (resp->status_code < 200 || resp->status_code >= 300) {
                parsed = MakeError(ErrorCode::NetworkError,
                                   std::format("HTTP status {}", resp->status_code));
            } else {
                const std::string_view body_sv(reinterpret_cast<const char*>(resp->body.data()),
                                               resp->body.size());
                parsed = ParseRssFeedXml(body_sv);
            }
        }
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        {
            std::scoped_lock lock(results_mutex_);
            fetch_results_.push_back(RssFetchResult{std::move(url), std::move(parsed)});
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

void RssManager::RequestTorrentDownload(std::string feed_url, std::string guid,
                                        std::string torrent_url, std::string category,
                                        std::string save_path, bool add_paused,
                                        std::chrono::milliseconds timeout) {
    if (torrent_url.empty() || stop_requested_.load(std::memory_order_relaxed)) {
        return;
    }

    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    bool filter_trackers_copy = false;
    BindConfig bind_copy;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        filter_trackers_copy = filter_trackers_;
        bind_copy = bind_cfg_;
    }

    pool_.Enqueue([this, feed_url = std::move(feed_url), guid = std::move(guid),
                   torrent_url = std::move(torrent_url), category = std::move(category),
                   save_path = std::move(save_path), add_paused, timeout, stop_flag = stop_flag_,
                   proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   filter_trackers = filter_trackers_copy, bind_cfg = bind_copy]() mutable {
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        Result<std::variant<std::vector<std::byte>, std::string>> target =
            MakeError(ErrorCode::NetworkError, "RSS torrent fetch aborted");
        std::string resolved_url = ResolveUrlReference(feed_url, torrent_url);
        std::string content_type;
        if (bind_cfg.IsBlocked()) {
            target = MakeError(ErrorCode::NetworkError, "RSS halted by interface kill-switch");
        } else {
            const ProxySettings* p_ptr = proxy.enabled ? &proxy : nullptr;
            const IpFilter* f_ptr = (filter_trackers && ip_filter) ? ip_filter.get() : nullptr;
            const BindConfig* b_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;
            auto resp = HttpClient::Get(resolved_url, timeout, 3, p_ptr, f_ptr, b_ptr);
            if (!resp) {
                target = std::unexpected(resp.error());
            } else if (resp->status_code >= 200 && resp->status_code < 300) {
                if (const auto ct = resp->headers.find("content-type"); ct != resp->headers.end()) {
                    content_type = ct->second;
                }
                const auto body = resp->body.empty()
                                      ? std::string_view{}
                                      : TrimSv({reinterpret_cast<const char*>(resp->body.data()),
                                                resp->body.size()});
                if (body.starts_with("magnet:?"))
                    target = std::string(body);
                else
                    target = std::move(resp->body);
            } else {
                const auto location = resp->headers.find("location");
                if (resp->status_code >= 300 && resp->status_code < 400 &&
                    location != resp->headers.end() && location->second.starts_with("magnet:?")) {
                    target = location->second;
                } else {
                    target = MakeError(ErrorCode::NetworkError,
                                       std::format("HTTP status {}", resp->status_code));
                }
            }
        }
        if (stop_flag->load(std::memory_order_relaxed)) {
            return;
        }
        {
            std::scoped_lock lock(results_mutex_);
            download_results_.push_back(RssTorrentDownloadResult{
                .feed_url = std::move(feed_url),
                .guid = std::move(guid),
                .torrent_url = std::move(resolved_url),
                .content_type = std::move(content_type),
                .category = std::move(category),
                .save_path = std::move(save_path),
                .add_paused = add_paused,
                .target = std::move(target),
            });
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

std::vector<RssFetchResult> RssManager::PopFetchResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<RssFetchResult> out;
    out.swap(fetch_results_);
    return out;
}

std::vector<RssTorrentDownloadResult> RssManager::PopDownloadResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<RssTorrentDownloadResult> out;
    out.swap(download_results_);
    return out;
}

} // namespace harbour
