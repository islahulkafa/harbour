#include "session/search_engine.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <optional>
#include <set>

#include "bencode/bencode.hpp"
#include "crypto/random.hpp"
#include "platform/dpapi.hpp"
#include "session/session.hpp"
#include "torrent/magnet_uri.hpp"
#include "tracker/http_client.hpp"
#include "tracker/url.hpp"

namespace harbour {
namespace {
constexpr std::size_t kMaxBytes = 8 * 1024 * 1024;
constexpr std::size_t kMaxRows = 2000;
constexpr std::size_t kMaxIndexers = 64;
constexpr std::string_view kSpace = " \r\n\t";

std::string GenerateRandomId() {
    std::array<std::byte, 16> bytes{};
    if (!FillRandomBytes(bytes))
        return {};

    constexpr std::string_view hex = "0123456789abcdef";
    std::string id;
    id.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        const auto value = std::to_integer<unsigned>(byte);
        id += hex[value >> 4U];
        id += hex[value & 0xFU];
    }
    return id;
}

std::string_view Trim(std::string_view text) {
    const auto start = text.find_first_not_of(kSpace);
    if (start == text.npos)
        return {};
    return text.substr(start, text.find_last_not_of(kSpace) - start + 1);
}

template <typename T> T Number(std::string_view text, T fallback = {}) {
    if (text.empty())
        return fallback;
    T value{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    return ec == std::errc{} && ptr == end ? value : fallback;
}

std::optional<std::string> Unescape(std::string_view text) {
    std::string out;
    while (!text.empty()) {
        const auto amp = text.find('&');
        out.append(text.substr(0, amp));
        if (amp == text.npos)
            break;
        text.remove_prefix(amp + 1);
        const auto end = text.find(';');
        if (end == text.npos)
            return std::nullopt;
        auto code = text.substr(0, end);
        text.remove_prefix(end + 1);
        if (code == "amp")
            out += '&';
        else if (code == "lt")
            out += '<';
        else if (code == "gt")
            out += '>';
        else if (code == "quot")
            out += '"';
        else if (code == "apos")
            out += '\'';
        else if (code.starts_with('#')) {
            const bool hex = code.starts_with("#x");
            code.remove_prefix(hex ? 2 : 1);
            unsigned cp{};
            const auto last = code.data() + code.size();
            const auto [ptr, ec] = std::from_chars(code.data(), last, cp, hex ? 16 : 10);
            if (ec != std::errc{} || ptr != last || cp == 0 || cp > 0x10ffff ||
                (cp >= 0xd800 && cp <= 0xdfff))
                return std::nullopt;
            if (cp < 128)
                out += static_cast<char>(cp);
            else {
                const int shift = cp < 0x800 ? 6 : cp < 0x10000 ? 12 : 18;
                const unsigned prefix = shift == 6 ? 0xc0 : shift == 12 ? 0xe0 : 0xf0;
                out += static_cast<char>(prefix | (cp >> shift));
                for (int i = shift - 6; i >= 0; i -= 6)
                    out += static_cast<char>(0x80 | ((cp >> i) & 63));
            }
        } else
            return std::nullopt;
    }
    return out;
}

struct Element {
    std::string_view name;
    std::map<std::string_view, std::string> attributes;
    std::string text;

    std::string_view Attr(std::string_view key) const {
        const auto it = attributes.find(key);
        return it == attributes.end() ? std::string_view{} : std::string_view(it->second);
    }
};

bool ReadXml(std::string_view xml, std::string_view root, auto visit) {
    if (xml.size() > kMaxBytes || xml.contains('\0'))
        return false;
    if (xml.starts_with("\xef\xbb\xbf"))
        xml.remove_prefix(3);
    std::vector<Element> stack;
    bool complete = false;
    auto skip = [&] { xml.remove_prefix(std::min(xml.size(), xml.find_first_not_of(kSpace))); };
    auto take = [&](std::string_view token) {
        if (!xml.starts_with(token))
            return false;
        xml.remove_prefix(token.size());
        return true;
    };
    auto name = [&] {
        constexpr std::string_view letters =
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_:";
        if (xml.empty() || !letters.contains(xml.front()))
            return std::string_view{};
        auto part = xml.substr(
            0, xml.find_first_not_of(
                   "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_:0123456789.-"));
        xml.remove_prefix(part.size());
        return part;
    };
    while (!xml.empty()) {
        if (!take("<")) {
            const auto raw = xml.substr(0, xml.find('<'));
            xml.remove_prefix(raw.size());
            if (stack.empty()) {
                if (!Trim(raw).empty())
                    return false;
            } else {
                auto text = Unescape(raw);
                if (!text)
                    return false;
                stack.back().text += *text;
            }
            continue;
        }
        if (xml.starts_with('?') || xml.starts_with('!')) {
            std::string_view marker;
            if (take("?"))
                marker = "?>";
            else if (take("!--"))
                marker = "-->";
            else if (take("![CDATA[") && !stack.empty())
                marker = "]]>";
            else
                return false;
            const auto end = xml.find(marker);
            if (end == xml.npos)
                return false;
            if (marker == "]]>")
                stack.back().text += xml.substr(0, end);
            xml.remove_prefix(end + marker.size());
            continue;
        }
        if (take("/")) {
            if (stack.empty() || stack.back().name != name())
                return false;
            skip();
            if (!take(">"))
                return false;
        } else {
            const auto tag = name();
            if (complete || tag.empty() || tag == "error" || stack.size() >= 64 ||
                (stack.empty() && tag != root))
                return false;
            auto& node = stack.emplace_back();
            node.name = tag;
            while (true) {
                const auto before = xml.size();
                skip();
                if (xml.starts_with('>') || xml.starts_with("/>"))
                    break;
                if (before == xml.size() || node.attributes.size() >= 128)
                    return false;
                const auto key = name();
                skip();
                if (key.empty() || !take("="))
                    return false;
                skip();
                if (xml.empty() || (xml.front() != '"' && xml.front() != '\''))
                    return false;
                const auto quote = xml.front();
                xml.remove_prefix(1);
                const auto end = xml.find(quote);
                if (end == xml.npos || xml.substr(0, end).contains('<'))
                    return false;
                auto value = Unescape(xml.substr(0, end));
                if (!value || !node.attributes.emplace(key, std::move(*value)).second)
                    return false;
                xml.remove_prefix(end + 1);
            }
            if (take(">"))
                continue;
            xml.remove_prefix(2);
        }
        const auto parent = stack.size() > 1 ? stack[stack.size() - 2].name : std::string_view{};
        visit(stack.back(), parent);
        stack.pop_back();
        complete = stack.empty();
    }
    return complete;
}

void SetLink(TorznabSearchResult& row, std::string_view url, bool preferred) {
    if (url.starts_with("magnet:?"))
        row.magnet_url = url;
    else if (!url.empty() && (preferred || row.download_url.empty()))
        row.download_url = url;
}

std::string MagnetHash(std::string_view url) {
    if (auto magnet = ParseMagnetUri(url)) {
        if (magnet->info_hash_v1)
            return ToHex(*magnet->info_hash_v1);
        if (magnet->info_hash_v2)
            return ToHex(*magnet->info_hash_v2);
    }
    return {};
}

std::string NormalizedHash(const TorznabSearchResult& row) {
    std::string hash(Trim(row.info_hash));
    for (auto& c : hash)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + 'a' - 'A');
    if (hash.starts_with("urn:btih:") || hash.starts_with("urn:btmh:"))
        hash.erase(0, 9);
    if (hash.size() == 68 && hash.starts_with("1220"))
        hash.erase(0, 4);
    if ((hash.size() == 40 || hash.size() == 64) &&
        hash.find_first_not_of("0123456789abcdef") == hash.npos)
        return hash;
    if (hash.size() == 32) {
        auto decoded = MagnetHash("magnet:?xt=urn:btih:" + hash);
        if (!decoded.empty())
            return decoded;
    }
    return row.magnet_url.empty() ? std::string{} : MagnetHash(row.magnet_url);
}
} // namespace

Result<std::vector<TorznabSearchResult>>
ParseTorznabFeed(std::string_view xml, std::string_view indexer_id, std::string_view indexer_name) {
    std::vector<TorznabSearchResult> rows;
    TorznabSearchResult row;
    bool channel = false;
    const bool ok = ReadXml(xml, "rss", [&](const Element& node, std::string_view parent) {
        if (node.name == "channel" && parent == "rss")
            channel = true;
        if (rows.size() >= kMaxRows)
            return;
        if (node.name == "item") {
            if (parent == "channel" && !row.title.empty()) {
                row.indexer_id = indexer_id;
                row.indexer_name = indexer_name;
                rows.push_back(std::move(row));
            }
            row = {};
            return;
        }
        if (parent != "item")
            return;
        auto key = node.name;
        auto value = Trim(node.text);
        if (key == "torznab:attr" || key == "newznab:attr") {
            key = node.Attr("name");
            value = Trim(node.Attr("value"));
        }
        if (key == "title")
            row.title = value;
        else if (key == "pubDate")
            row.published = value;
        else if (key == "link")
            SetLink(row, value, false);
        else if (key == "enclosure") {
            SetLink(row, node.Attr("url"), true);
            if (!row.size_bytes)
                row.size_bytes = Number<std::uint64_t>(node.Attr("length"));
        } else if (key == "magneturl")
            SetLink(row, value, true);
        else if (key == "infohash")
            row.info_hash = value;
        else if (key == "category" && row.category.empty())
            row.category = value;
        else if (key == "size")
            row.size_bytes = Number(value, row.size_bytes);
        else if (key == "seeders")
            row.seeders = Number<std::uint32_t>(value);
        else if (key == "peers")
            row.peers = Number<std::uint32_t>(value);
        else if (key == "downloadvolumefactor") {
            const double factor = Number(value, 1.0);
            if (std::isfinite(factor) && factor >= 0)
                row.download_volume_factor = factor;
        }
    });
    if (!ok || !channel)
        return MakeError(ErrorCode::ParseError, "Invalid Torznab feed");
    return rows;
}

Result<std::vector<TorznabCategory>> ParseTorznabCaps(std::string_view xml) {
    std::vector<TorznabCategory> categories;
    std::vector<TorznabCategory> children;
    const bool ok = ReadXml(xml, "caps", [&](const Element& node, std::string_view parent) {
        if (categories.size() + children.size() >= 1024)
            return;
        const auto id = Number<std::uint32_t>(node.Attr("id"));
        const auto name = node.Attr("name");
        if (!id || name.empty() || name.size() > 256)
            return;
        if (node.name == "category" && parent == "categories")
            categories.emplace_back(id, std::string(name));
        else if (node.name == "subcat" && parent == "category")
            children.emplace_back(id, std::string(name));
    });
    if (!ok)
        return MakeError(ErrorCode::ParseError, "Invalid Torznab capabilities");
    categories.insert(categories.end(), children.begin(), children.end());
    return categories;
}

std::vector<TorznabSearchResult> DeduplicateSearchResults(std::vector<TorznabSearchResult> rows) {
    std::ranges::stable_sort(rows, std::greater{}, &TorznabSearchResult::seeders);
    std::map<std::string, std::size_t> seen;
    std::vector<TorznabSearchResult> result;
    for (auto& row : rows) {
        row.info_hash = NormalizedHash(row);
        if (!row.info_hash.empty()) {
            const auto [it, added] = seen.emplace(row.info_hash, result.size());
            if (!added) {
                auto& best = result[it->second];
                if (best.magnet_url.empty())
                    best.magnet_url = std::move(row.magnet_url);
                if (best.download_url.empty())
                    best.download_url = std::move(row.download_url);
                continue;
            }
        }
        result.push_back(std::move(row));
    }
    return result;
}

std::vector<std::byte> EncodeSearchIndexers(const std::vector<TorznabIndexerConfig>& indexers) {
    BencodeList entries;
    for (const auto& cfg : indexers) {
        BencodeList categories;
        for (const auto& cat : cfg.categories) {
            categories.emplace_back(
                BencodeDict{{"id", BencodeValue{cat.id}}, {"name", BencodeValue{cat.name}}});
        }
        BencodeDict entry{{"id", BencodeValue{cfg.id}},
                          {"name", BencodeValue{cfg.name}},
                          {"url", BencodeValue{cfg.url}},
                          {"enabled", BencodeValue{cfg.enabled}},
                          {"categories", BencodeValue{std::move(categories)}},
                          {"last_status", BencodeValue{cfg.last_status}}};
        if (!cfg.api_key.empty()) {
            if (auto enc = ProtectUserSecret(cfg.api_key, "harbour.torznab_api_key");
                enc.has_value()) {
                entry.emplace("api_key_dpapi",
                              BencodeValue{std::string(reinterpret_cast<const char*>(enc->data()),
                                                       enc->size())});
            }
        }
        entries.emplace_back(std::move(entry));
    }
    return EncodeBencode(BencodeValue{std::move(entries)});
}

namespace {
bool HttpUrl(std::string_view url) {
    if (url.size() > 16384 ||
        std::ranges::any_of(url, [](unsigned char c) { return c <= 32 || c == 127; }))
        return false;
    const auto parsed = ParseUrl(url);
    return parsed && (parsed->scheme == "https" || parsed->scheme == "http");
}

bool ValidIndexer(const TorznabIndexerConfig& cfg) {
    return !cfg.id.empty() && cfg.id.size() <= 128 && !cfg.name.empty() && cfg.name.size() <= 256 &&
           cfg.api_key.size() <= 4096 && cfg.url.size() <= 4096 &&
           cfg.url.find_first_of("?#@") == cfg.url.npos && HttpUrl(cfg.url);
}

template <typename T> const T* Field(const BencodeValue& entry, std::string_view key) {
    const auto* dict = entry.AsDict();
    if (!dict)
        return nullptr;
    const auto it = dict->find(key);
    return it == dict->end() ? nullptr : std::get_if<T>(&it->second.data);
}
} // namespace

Result<std::vector<TorznabIndexerConfig>> DecodeSearchIndexers(std::span<const std::byte> data,
                                                               std::size_t* failed_secret_count) {
    if (failed_secret_count != nullptr) {
        *failed_secret_count = 0U;
    }
    const auto invalid = MakeError(ErrorCode::ParseError, "Invalid search indexer state");
    if (data.size() > kMaxBytes)
        return invalid;
    auto root = DecodeBencode(data, 8);
    if (!root || !root->AsList() || root->AsList()->size() > kMaxIndexers)
        return invalid;
    std::set<std::string> ids;
    std::vector<TorznabIndexerConfig> configs;
    for (const auto& entry : *root->AsList()) {
        const auto* id = Field<std::string>(entry, "id");
        const auto* name = Field<std::string>(entry, "name");
        const auto* url = Field<std::string>(entry, "url");
        const auto* dpapi_key = Field<std::string>(entry, "api_key_dpapi");
        const auto* legacy_key = Field<std::string>(entry, "api_key");
        const auto* enabled = Field<BencodeInt>(entry, "enabled");
        const auto* categories = Field<BencodeList>(entry, "categories");
        const auto* status = Field<std::string>(entry, "last_status");
        if (!id || !name || !url || !enabled || !categories || !status ||
            (*enabled != 0 && *enabled != 1) || categories->size() > 1024 ||
            !ids.insert(*id).second)
            return invalid;
        std::string resolved_key;
        if (dpapi_key != nullptr) {
            if (dpapi_key->size() > 8192U) {
                return invalid;
            }
            const auto bytes =
                std::as_bytes(std::span<const char>(dpapi_key->data(), dpapi_key->size()));
            if (auto dec = UnprotectUserSecret(bytes, "harbour.torznab_api_key"); dec.has_value()) {
                resolved_key = std::move(*dec);
            } else if (failed_secret_count != nullptr) {
                ++(*failed_secret_count);
            }
        } else if (legacy_key != nullptr) {
            resolved_key = *legacy_key;
        }
        const bool has_key = !resolved_key.empty();
        TorznabIndexerConfig cfg{*id,           *name, *url,    std::move(resolved_key),
                                 *enabled != 0, {},    *status, has_key};
        if (!ValidIndexer(cfg))
            return invalid;
        for (const auto& cat : *categories) {
            const auto* number = Field<BencodeInt>(cat, "id");
            const auto* label = Field<std::string>(cat, "name");
            if (!number || !std::in_range<std::uint32_t>(*number) || !label)
                return invalid;
            cfg.categories.emplace_back(static_cast<std::uint32_t>(*number), *label);
        }
        configs.push_back(std::move(cfg));
    }
    return configs;
}

namespace {
Result<std::vector<TorznabIndexerConfig>> Load(const std::filesystem::path& path,
                                               std::size_t* failed_secret_count) {
    if (failed_secret_count != nullptr) {
        *failed_secret_count = 0U;
    }
    std::error_code ec;
    if (path.empty() || (!std::filesystem::exists(path, ec) && !ec))
        return std::vector<TorznabIndexerConfig>{};
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxBytes)
        return MakeError(ErrorCode::IoError, "Invalid indexer file size");
    std::ifstream input(path, std::ios::binary);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
        return MakeError(ErrorCode::IoError, "Cannot read indexers");
    return DecodeSearchIndexers(bytes, failed_secret_count);
}

bool Save(const std::filesystem::path& path, const std::vector<TorznabIndexerConfig>& configs) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return false;
    auto tmp = path;
    tmp += ".tmp";
    auto bytes = EncodeSearchIndexers(configs);
    if (bytes.size() > kMaxBytes)
        return false;
    std::ofstream output(tmp, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (output)
        std::filesystem::rename(tmp, path, ec);
    if (output && !ec)
        return true;
    std::filesystem::remove(tmp, ec);
    return false;
}

Result<HttpResponse> Fetch(Session& session, std::string_view url, int redirects = 3) {
    if (!HttpUrl(url))
        return MakeError(ErrorCode::InvalidArgument, "Invalid HTTP URL");
    const auto settings = session.CurrentSettings();
    BindConfig bind;
    if (!settings.bind_interface.empty()) {
        const auto iface =
            ResolveBoundInterface(settings.bind_interface, EnumerateNetworkInterfaces());
        if (iface.requested && !iface.available)
            return MakeError(ErrorCode::NetworkError, "Interface unavailable");
        bind = {iface.requested, iface.ipv4, iface.ipv6};
    }
    std::optional<IpFilter> filter;
    if (settings.ip_filter.enabled && settings.ip_filter.filter_trackers) {
        auto loaded = IpFilter::LoadFromFile(settings.ip_filter.file_path);
        if (!loaded)
            return std::unexpected(loaded.error());
        filter = std::move(*loaded);
    }
    return HttpClient::Get(url, std::chrono::seconds(10), redirects, &settings.proxy,
                           filter ? &*filter : nullptr, &bind);
}

std::string RequestUrl(const TorznabIndexerConfig& cfg, std::string_view type) {
    std::string url = cfg.url;
    if (url.find('/', url.find("://") + 3) == url.npos)
        url += '/';
    url += "?t=";
    url += type;
    if (!cfg.api_key.empty())
        url += "&apikey=" + PercentEncodeString(cfg.api_key);
    return url;
}

std::string_view Body(const HttpResponse& response) {
    if (response.status_code != 200 || response.body.empty())
        return {};
    return {reinterpret_cast<const char*>(response.body.data()), response.body.size()};
}

Result<TorrentId> Download(Session& session, std::stop_token stop, const TorznabSearchResult& row,
                           const std::string& category, bool paused) {
    auto add = [&](std::string_view uri) -> Result<TorrentId> {
        if (stop.stop_requested())
            return MakeError(ErrorCode::Cancelled, "Cancelled");
        auto added = session.AddMagnet(uri, {}, category, std::nullopt, paused);
        if (!added)
            return MakeError(added.error().code, "Invalid magnet link");
        return added;
    };
    if (!row.magnet_url.empty()) {
        auto added = add(row.magnet_url);
        if (added || (row.download_url.empty() && row.info_hash.empty()))
            return added;
    }
    std::string url = row.download_url;
    if (url.empty()) {
        if (row.info_hash.empty())
            return MakeError(ErrorCode::NotFound, "Result has no download link or info hash");
        return add(
            (row.info_hash.size() == 40 ? "magnet:?xt=urn:btih:" : "magnet:?xt=urn:btmh:1220") +
            row.info_hash);
    }
    for (int hop = 0; hop <= 3 && !stop.stop_requested(); ++hop) {
        auto response = Fetch(session, url, 0);
        if (stop.stop_requested())
            break;
        if (!response)
            return std::unexpected(response.error());
        if (response->status_code == 200) {
            const auto body = Trim(Body(*response));
            if (body.starts_with("magnet:?"))
                return add(body);
            if (body.empty())
                return MakeError(ErrorCode::ProtocolError, "Server returned an empty response");
            auto added =
                session.AddTorrentBytes(response->body, {}, {}, category, std::nullopt, paused);
            if (!added)
                return MakeError(added.error().code, "Server did not return a valid torrent file");
            return added;
        }
        if (response->status_code < 300 || response->status_code >= 400) {
            return MakeError(ErrorCode::ProtocolError,
                             std::format("Server returned HTTP {}", response->status_code));
        }
        const auto loc = response->headers.find("location");
        if (loc == response->headers.end() || loc->second.empty())
            return MakeError(ErrorCode::ProtocolError, "Redirect has no destination");
        if (loc->second.starts_with("magnet:?"))
            return add(loc->second);
        url = ResolveUrlReference(url, loc->second);
    }
    if (stop.stop_requested())
        return MakeError(ErrorCode::Cancelled, "Cancelled");
    return MakeError(ErrorCode::ProtocolError, "Too many redirects");
}
} // namespace

SearchEngine::~SearchEngine() noexcept { Stop(); }

void SearchEngine::Start(std::filesystem::path state_dir) {
    Stop();
    const auto path = state_dir.empty() ? state_dir : state_dir / "search_indexers.bencode";
    std::size_t failed_secrets = 0U;
    auto loaded = Load(path, &failed_secrets);
    if (failed_secrets > 0U) {
        session_.AppendLog(LogLevel::Warning, LogCategory::Session,
                           std::format("Cleared {} Torznab API key(s) that could not be decrypted "
                                       "by the current Windows user",
                                       failed_secrets));
    }
    std::scoped_lock lock(mutex_);
    path_ = path;
    state_ = {};
    if (loaded)
        state_.indexers = std::move(*loaded);
    else
        state_.status = "Could not load search indexers";
    running_ = true;
    for (int i = 0; i < 8; ++i)
        workers_.emplace_back([this](std::stop_token stop) { Worker(stop); });
}

void SearchEngine::Stop() {
    {
        std::scoped_lock lock(mutex_);
        running_ = false;
        ResetSearchLocked();
        jobs_.clear();
    }
    for (auto& worker : workers_)
        worker.request_stop();
    workers_.clear();
    if (dirty_) {
        if (!Save(path_, state_.indexers)) {
            std::scoped_lock lock(mutex_);
            state_.status = "Could not save search indexers";
        }
        dirty_ = false;
    }
}

void SearchEngine::SaveLocked() {
    if (path_.empty())
        return;
    dirty_ = true;
    ready_.notify_one();
}

void SearchEngine::Worker(std::stop_token stop) {
    while (!stop.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, stop, [this] { return !jobs_.empty() || (dirty_ && !saving_); });
            if (!running_ || stop.stop_requested())
                return;
            if (dirty_ && !saving_) {
                dirty_ = false;
                saving_ = true;
                job.run = [this, configs = state_.indexers](std::stop_token) {
                    const bool ok = Save(path_, configs);
                    std::scoped_lock guard(mutex_);
                    saving_ = false;
                    if (!ok)
                        state_.status = "Could not save search indexers";
                };
            } else {
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
        }
        job.run(stop);
    }
}

SearchSnapshot SearchEngine::Snapshot() const {
    std::scoped_lock lock(mutex_);
    auto snapshot = state_;
    for (auto& cfg : snapshot.indexers) {
        cfg.has_api_key = !cfg.api_key.empty();
        cfg.api_key.clear();
    }
    for (auto& row : snapshot.results) {
        row.magnet_url.clear();
        row.download_url.clear();
    }
    return snapshot;
}

void SearchEngine::ResetSearchLocked() {
    ++generation_;
    std::erase_if(jobs_, [](const Job& job) { return job.search; });
    pending_ = failures_ = 0;
    state_.results.clear();
    state_.active_query.clear();
    state_.active_category.clear();
    state_.searching = false;
    state_.status.clear();
}

void SearchEngine::ClearTorznabSearch() {
    std::scoped_lock lock(mutex_);
    ResetSearchLocked();
}

void SearchEngine::UpsertSearchIndexer(TorznabIndexerConfig config) {
    std::scoped_lock lock(mutex_);
    if (!running_)
        return;
    if (config.id.empty()) {
        config.id = GenerateRandomId();
        if (config.id.empty()) {
            state_.status = "Could not generate indexer ID";
            return;
        }
    }
    auto& entries = state_.indexers;
    auto it = std::ranges::find(entries, config.id, &TorznabIndexerConfig::id);
    if (!ValidIndexer(config) || (entries.size() >= kMaxIndexers && it == entries.end())) {
        state_.status = "Invalid indexer or indexer limit reached";
        return;
    }
    ResetSearchLocked();
    config.categories.clear();
    config.last_status.clear();
    if (it != entries.end()) {
        if (config.api_key.empty())
            config.api_key = it->api_key;
        if (config.url == it->url && config.api_key == it->api_key) {
            config.categories = std::move(it->categories);
            config.last_status = std::move(it->last_status);
        }
        *it = std::move(config);
    } else
        entries.push_back(std::move(config));
    SaveLocked();
}

void SearchEngine::RemoveSearchIndexer(std::string id) {
    std::scoped_lock lock(mutex_);
    if (!running_)
        return;
    if (std::erase_if(state_.indexers, [&](const auto& cfg) { return cfg.id == id; })) {
        ResetSearchLocked();
        SaveLocked();
    }
}

void SearchEngine::TestSearchIndexer(std::string id) {
    std::scoped_lock lock(mutex_);
    const auto it = std::ranges::find(state_.indexers, id, &TorznabIndexerConfig::id);
    if (!running_ || it == state_.indexers.end())
        return;
    if (jobs_.size() >= 128) {
        state_.status = "Search queue full";
        return;
    }
    jobs_.push_back(
        {false, [this, id, url = RequestUrl(*it, "caps")](std::stop_token stop) {
             auto response = Fetch(session_, url);
             if (stop.stop_requested())
                 return;
             auto categories = ParseTorznabCaps(response ? Body(*response) : std::string_view{});
             std::scoped_lock guard(mutex_);
             const auto cfg = std::ranges::find(state_.indexers, id, &TorznabIndexerConfig::id);
             if (!running_ || cfg == state_.indexers.end() || RequestUrl(*cfg, "caps") != url)
                 return;
             cfg->last_status = categories ? "OK" : "Indexer test failed";
             if (categories)
                 cfg->categories = std::move(*categories);
             SaveLocked();
         }});
    ready_.notify_one();
}

void SearchEngine::StartTorznabSearch(std::string query, std::string category,
                                      std::vector<std::string> indexer_ids) {
    std::scoped_lock lock(mutex_);
    if (!running_)
        return;
    ResetSearchLocked();
    state_.active_query = std::move(query);
    state_.active_category = std::move(category);
    std::string params = "&q=" + PercentEncodeString(state_.active_query);
    if (!state_.active_category.empty())
        params += "&cat=" + PercentEncodeString(state_.active_category);
    for (const auto& cfg : state_.indexers) {
        if (!cfg.enabled ||
            (!indexer_ids.empty() && std::ranges::find(indexer_ids, cfg.id) == indexer_ids.end()))
            continue;
        ++pending_;
        jobs_.push_back({true, [this, generation = generation_, id = cfg.id, name = cfg.name,
                                url = RequestUrl(cfg, "search") + params](std::stop_token stop) {
                             auto response = Fetch(session_, url);
                             if (stop.stop_requested())
                                 return;
                             auto rows = ParseTorznabFeed(
                                 response ? Body(*response) : std::string_view{}, id, name);
                             if (rows) {
                                 for (auto& row : *rows) {
                                     if (!row.download_url.empty())
                                         row.download_url =
                                             ResolveUrlReference(url, row.download_url);
                                 }
                             }
                             FinishSearch(generation, std::move(rows));
                         }});
    }
    state_.searching = pending_ > 0;
    state_.status = pending_ ? "Searching" : "No enabled indexers selected";
    ready_.notify_all();
}

void SearchEngine::FinishSearch(std::uint64_t generation,
                                Result<std::vector<TorznabSearchResult>> rows) {
    std::scoped_lock lock(mutex_);
    if (generation != generation_ || !running_)
        return;
    if (!rows)
        ++failures_;
    else {
        auto& results = state_.results;
        results.insert(results.end(), std::make_move_iterator(rows->begin()),
                       std::make_move_iterator(rows->end()));
        results = DeduplicateSearchResults(std::move(results));
        if (results.size() > kMaxRows)
            results.resize(kMaxRows);
        for (std::size_t i = 0; i < results.size(); ++i) {
            if (results[i].id.empty())
                results[i].id = std::format("{}-{}-{}", generation_, pending_, i);
        }
    }
    if (--pending_ == 0) {
        state_.searching = false;
        state_.status =
            failures_ ? std::format("{} indexer(s) failed", failures_) : "Search complete";
    }
}

void SearchEngine::DownloadSearchResult(std::string id, std::string category, bool paused) {
    std::scoped_lock lock(mutex_);
    if (!running_)
        return;
    const auto it = std::ranges::find(state_.results, id, &TorznabSearchResult::id);
    if (it == state_.results.end()) {
        state_.status = "Download failed: Result is no longer available";
        return;
    }
    if (jobs_.size() >= 128) {
        state_.status = "Download failed: Too many pending requests";
        return;
    }
    state_.status = "Downloading result...";
    jobs_.push_back({false, [this, generation = generation_, row = *it,
                             category = std::move(category), paused](std::stop_token stop) {
                         const auto added = Download(session_, stop, row, category, paused);
                         std::scoped_lock guard(mutex_);
                         if (running_ && generation == generation_ && !stop.stop_requested()) {
                             state_.status = added ? "Torrent added"
                                                   : "Download failed: " + added.error().message;
                         }
                     }});
    ready_.notify_one();
}
} // namespace harbour
