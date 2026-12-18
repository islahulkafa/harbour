#include "net/web_seed_manager.hpp"

#include <algorithm>
#include <cctype>
#include <format>

#include "storage/piece_mapper.hpp"
#include "tracker/http_client.hpp"

namespace harbour {

namespace {

[[nodiscard]] bool IsUnreservedUrlChar(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == '.' || c == '~';
}

[[nodiscard]] std::string EncodeUrlSegment(std::string_view seg) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(seg.size());
    for (unsigned char c : seg) {
        if (IsUnreservedUrlChar(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4U) & 0x0FU]);
            out.push_back(kHex[c & 0x0FU]);
        }
    }
    return out;
}

[[nodiscard]] std::string EncodeRelativePath(const std::filesystem::path& rel) {
    std::string out;
    bool first = true;
    for (const auto& part : rel) {
        const std::string seg = part.generic_string();
        if (seg.empty() || seg == ".") {
            continue;
        }
        if (!first) {
            out.push_back('/');
        }
        first = false;
        out += EncodeUrlSegment(seg);
    }
    return out;
}

} // namespace

std::string ResolveWebSeedUrl(std::string_view base_url, const TorrentMeta& meta,
                              std::size_t file_index) {
    std::string base(base_url);
    const bool is_single_file =
        meta.files.size() == 1U && meta.files[0].relative_path.generic_string() == meta.name;
    if (is_single_file) {
        if (!base.empty() && base.back() == '/') {
            return base + EncodeUrlSegment(meta.name);
        }
        return base;
    }

    if (!base.empty() && base.back() != '/') {
        base.push_back('/');
    }
    if (file_index < meta.files.size()) {
        base += EncodeRelativePath(meta.files[file_index].relative_path);
    }
    return base;
}

WebSeedManager::WebSeedManager(WakeCallback wake_callback)
    : wake_callback_(std::move(wake_callback)), pool_(2U) {}

WebSeedManager::~WebSeedManager() noexcept { pool_.Shutdown(); }

void WebSeedManager::UpdateNetworkConfig(ProxySettings proxy,
                                         std::shared_ptr<const IpFilter> ip_filter,
                                         BindConfig bind_cfg, bool anonymous_mode) {
    std::scoped_lock lock(config_mutex_);
    proxy_ = std::move(proxy);
    ip_filter_ = std::move(ip_filter);
    bind_cfg_ = std::move(bind_cfg);
    anonymous_mode_ = anonymous_mode;
}

void WebSeedManager::RequestPiece(TorrentId torrent_id, std::string base_url, TorrentMeta meta,
                                  std::uint32_t piece, std::chrono::milliseconds timeout) {
    ProxySettings proxy_copy;
    std::shared_ptr<const IpFilter> filter_copy;
    BindConfig bind_copy;
    bool anon_copy = false;
    {
        std::scoped_lock lock(config_mutex_);
        proxy_copy = proxy_;
        filter_copy = ip_filter_;
        bind_copy = bind_cfg_;
        anon_copy = anonymous_mode_;
    }

    pool_.Enqueue([this, torrent_id, base_url = std::move(base_url), meta = std::move(meta), piece,
                   timeout, proxy = std::move(proxy_copy), ip_filter = std::move(filter_copy),
                   bind_cfg = bind_copy, anon = anon_copy]() mutable {
        const std::uint32_t piece_size = meta.PieceSize(piece);
        if (piece_size == 0U) {
            std::scoped_lock lock(results_mutex_);
            results_.push_back(WebSeedPieceResult{
                .torrent_id = torrent_id,
                .url = std::move(base_url),
                .piece = piece,
                .data = MakeError(ErrorCode::InvalidArgument, "Invalid WebSeed piece index")});
            if (wake_callback_) {
                wake_callback_();
            }
            return;
        }

        const PieceMapper mapper(meta);
        const auto slices = mapper.MapPieceRange(piece, 0U, piece_size);
        std::vector<std::byte> piece_bytes;
        piece_bytes.reserve(piece_size);

        const ProxySettings* proxy_ptr = proxy.enabled ? &proxy : nullptr;
        const IpFilter* filter_ptr = ip_filter ? ip_filter.get() : nullptr;
        const BindConfig* bind_ptr = bind_cfg.restricted ? &bind_cfg : nullptr;

        {
            std::scoped_lock hlock(health_mutex_);
            if (const auto hit = url_health_.find(base_url);
                hit != url_health_.end() &&
                std::chrono::steady_clock::now() < hit->second.cooldown_until) {
                std::scoped_lock lock(results_mutex_);
                results_.push_back(WebSeedPieceResult{
                    .torrent_id = torrent_id,
                    .url = std::move(base_url),
                    .piece = piece,
                    .data = MakeError(ErrorCode::Timeout, "WebSeed URL cooling down")});
                if (wake_callback_) {
                    wake_callback_();
                }
                return;
            }
        }

        Result<std::vector<std::byte>> final_res = std::vector<std::byte>{};
        std::optional<std::uint32_t> retry_after_hint;
        int last_status = 0;
        for (const auto& slice : slices) {
            if (slice.length == 0U) {
                continue;
            }
            const std::string target_url = ResolveWebSeedUrl(base_url, meta, slice.file_index);
            const std::uint64_t range_end = slice.file_offset + slice.length - 1U;
            const std::vector<std::pair<std::string, std::string>> headers{
                {"Range", std::format("bytes={}-{}", slice.file_offset, range_end)}};
            auto resp = HttpClient::Request("GET", target_url, headers, {}, timeout, 3, proxy_ptr,
                                            filter_ptr, bind_ptr, AddressFamilyFilter::Any, anon);
            if (!resp) {
                final_res = std::unexpected(resp.error());
                break;
            }
            last_status = resp->status_code;
            if (resp->status_code == 206) {
                if (resp->body.size() < slice.length) {
                    final_res =
                        MakeError(ErrorCode::NetworkError, "Truncated WebSeed 206 response");
                    break;
                }
                piece_bytes.insert(piece_bytes.end(), resp->body.begin(),
                                   resp->body.begin() + static_cast<std::ptrdiff_t>(slice.length));
            } else if (resp->status_code == 200) {
                if (resp->body.size() < slice.file_offset + slice.length) {
                    final_res =
                        MakeError(ErrorCode::NetworkError, "Truncated WebSeed 200 response");
                    break;
                }
                const auto start_it =
                    resp->body.begin() + static_cast<std::ptrdiff_t>(slice.file_offset);
                piece_bytes.insert(piece_bytes.end(), start_it,
                                   start_it + static_cast<std::ptrdiff_t>(slice.length));
            } else {
                if (resp->status_code == 429 || resp->status_code == 503) {
                    if (const auto ra = resp->headers.find("retry-after");
                        ra != resp->headers.end()) {
                        retry_after_hint = ParseRetryAfterSeconds(ra->second);
                    }
                }
                final_res = MakeError(ErrorCode::NetworkError,
                                      std::format("WebSeed returned HTTP {}", resp->status_code));
                break;
            }
        }

        if (final_res.has_value()) {
            if (piece_bytes.size() != piece_size) {
                final_res = MakeError(ErrorCode::NetworkError, "WebSeed piece size mismatch");
            } else {
                final_res = std::move(piece_bytes);
            }
        }

        {
            std::scoped_lock hlock(health_mutex_);
            auto& health = url_health_[base_url];
            if (final_res.has_value()) {
                health.consecutive_failures = 0U;
                health.cooldown_until = {};
            } else {
                ++health.consecutive_failures;
                std::uint32_t delay_sec = 0U;
                if (retry_after_hint.has_value()) {
                    delay_sec = std::clamp<std::uint32_t>(*retry_after_hint, 1U, 600U);
                } else if (last_status == 429 || last_status == 503) {
                    const std::uint32_t shift =
                        std::min<std::uint32_t>(health.consecutive_failures - 1U, 6U);
                    delay_sec = std::min<std::uint32_t>(5U << shift, 300U);
                } else {
                    const std::uint32_t shift =
                        std::min<std::uint32_t>(health.consecutive_failures - 1U, 6U);
                    delay_sec = std::min<std::uint32_t>(2U << shift, 120U);
                }
                health.cooldown_until =
                    std::chrono::steady_clock::now() + std::chrono::seconds(delay_sec);
            }
        }

        {
            std::scoped_lock lock(results_mutex_);
            results_.push_back(WebSeedPieceResult{.torrent_id = torrent_id,
                                                  .url = std::move(base_url),
                                                  .piece = piece,
                                                  .data = std::move(final_res)});
        }
        if (wake_callback_) {
            wake_callback_();
        }
    });
}

std::vector<WebSeedPieceResult> WebSeedManager::PopResults() {
    std::scoped_lock lock(results_mutex_);
    std::vector<WebSeedPieceResult> out;
    out.swap(results_);
    return out;
}

bool WebSeedManager::IsUrlCoolingDown(std::string_view base_url) const {
    std::scoped_lock hlock(health_mutex_);
    const auto it = url_health_.find(std::string(base_url));
    if (it == url_health_.end()) {
        return false;
    }
    return std::chrono::steady_clock::now() < it->second.cooldown_until;
}

} // namespace harbour
