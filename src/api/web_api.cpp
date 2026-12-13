#include "api/web_api.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <string>
#include <vector>

#include "api/json.hpp"
#include "api/web_ui_bundle.hpp"
#include "core/version.hpp"
#include "crypto/random.hpp"
#include "session/session.hpp"

namespace harbour {

namespace {

std::string_view TorrentStateName(TorrentState st) noexcept {
    switch (st) {
    case TorrentState::Checking:
        return "checking";
    case TorrentState::FetchingMetadata:
        return "fetching_metadata";
    case TorrentState::Downloading:
        return "downloading";
    case TorrentState::Seeding:
        return "seeding";
    case TorrentState::Queued:
        return "queued";
    case TorrentState::Paused:
        return "paused";
    case TorrentState::Error:
        return "error";
    }
    return "unknown";
}

std::string_view TorrentVersionName(TorrentVersion v) noexcept {
    switch (v) {
    case TorrentVersion::V1:
        return "v1";
    case TorrentVersion::V2:
        return "v2";
    case TorrentVersion::Hybrid:
        return "hybrid";
    }
    return "v1";
}

HttpServerResponse JsonError(int code, std::string_view status_text, std::string_view msg) {
    JsonObject obj;
    obj.emplace("error", JsonValue{msg});
    return HttpServerResponse{
        code,
        std::string(status_text),
        "application/json; charset=utf-8",
        SerializeJson(JsonValue{std::move(obj)}),
        {},
    };
}

HttpServerResponse JsonOk(JsonValue v, int code = 200, std::string_view status_text = "OK") {
    return HttpServerResponse{
        code,
        std::string(status_text),
        "application/json; charset=utf-8",
        SerializeJson(v),
        {},
    };
}

std::optional<std::vector<std::byte>> DecodeBase64(std::string_view in) {
    static constexpr std::array<int, 256> kTable = []() consteval {
        std::array<int, 256> t{};
        t.fill(-1);
        for (int i = 0; i < 26; ++i) {
            t[static_cast<std::size_t>('A' + i)] = i;
            t[static_cast<std::size_t>('a' + i)] = 26 + i;
        }
        for (int i = 0; i < 10; ++i) {
            t[static_cast<std::size_t>('0' + i)] = 52 + i;
        }
        t[static_cast<std::size_t>('+')] = 62;
        t[static_cast<std::size_t>('/')] = 63;
        return t;
    }();

    std::vector<std::byte> out;
    out.reserve((in.size() * 3U) / 4U);
    int val = 0;
    int valb = -8;
    for (unsigned char c : in) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        }
        if (c == '=') {
            break;
        }
        const int d = kTable[c];
        if (d == -1) {
            return std::nullopt;
        }
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<std::byte>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

JsonObject TorrentSummaryToJson(const TorrentSnapshot& t) {
    JsonObject o;
    o.emplace("id", JsonValue{static_cast<std::int64_t>(t.id)});
    o.emplace("name", JsonValue{t.name});
    o.emplace("info_hash", JsonValue{t.info_hash_hex});
    o.emplace("version", JsonValue{TorrentVersionName(t.version)});
    o.emplace("state", JsonValue{TorrentStateName(t.state)});
    o.emplace("error_message", JsonValue{t.error_message});
    o.emplace("progress", JsonValue{t.progress});
    o.emplace("total_bytes", JsonValue{static_cast<std::int64_t>(t.total_bytes)});
    o.emplace("wanted_bytes", JsonValue{static_cast<std::int64_t>(t.wanted_bytes)});
    o.emplace("verified_bytes", JsonValue{static_cast<std::int64_t>(t.verified_bytes)});
    o.emplace("downloaded_bytes", JsonValue{static_cast<std::int64_t>(t.downloaded_bytes)});
    o.emplace("uploaded_bytes", JsonValue{static_cast<std::int64_t>(t.uploaded_bytes)});
    o.emplace("download_bps", JsonValue{t.download_bps});
    o.emplace("upload_bps", JsonValue{t.upload_bps});
    o.emplace("eta_seconds", JsonValue{t.eta_seconds});
    o.emplace("connected_peers", JsonValue{static_cast<std::int64_t>(t.connected_peers)});
    o.emplace("connected_seeds", JsonValue{static_cast<std::int64_t>(t.connected_seeds)});
    o.emplace("total_seeders", JsonValue{static_cast<std::int64_t>(t.total_seeders)});
    o.emplace("total_leechers", JsonValue{static_cast<std::int64_t>(t.total_leechers)});
    o.emplace("category", JsonValue{t.category});
    o.emplace("save_path", JsonValue{t.save_path});
    o.emplace("sequential", JsonValue{t.sequential});
    o.emplace("first_last", JsonValue{t.first_last_piece_priority});
    o.emplace("super_seeding", JsonValue{t.super_seeding});
    o.emplace("auto_tmm", JsonValue{t.auto_tmm});
    o.emplace("download_limit_bps", JsonValue{static_cast<std::int64_t>(t.download_limit_bps)});
    o.emplace("upload_limit_bps", JsonValue{static_cast<std::int64_t>(t.upload_limit_bps)});
    o.emplace("piece_count", JsonValue{static_cast<std::int64_t>(t.piece_count)});
    o.emplace("piece_length", JsonValue{static_cast<std::int64_t>(t.piece_length)});
    JsonArray tags;
    for (const auto& tag : t.tags) {
        tags.emplace_back(tag);
    }
    o.emplace("tags", JsonValue{std::move(tags)});
    return o;
}

std::optional<TorrentId> ParseTorrentId(std::string_view s) noexcept {
    TorrentId id = 0U;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), id);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size() || id == 0U) {
        return std::nullopt;
    }
    return id;
}

} // namespace

std::string GenerateRandomApiToken() {
    std::array<std::byte, 16> raw{};
    (void)FillRandomBytes(raw);
    std::string hex;
    hex.reserve(32U);
    for (std::byte b : raw) {
        hex += std::format("{:02x}", static_cast<unsigned int>(b));
    }
    return hex;
}

WebApiController::WebApiController(Session& session) : session_(session) {}

WebApiController::~WebApiController() noexcept { Stop(); }

Result<void> WebApiController::ApplyConfig(const WebApiSettings& cfg) {
    if (!cfg.enabled) {
        Stop();
        active_cfg_ = cfg;
        return {};
    }
    if (server_.IsRunning() && cfg == active_cfg_) {
        return {};
    }
    Stop();
    active_cfg_ = cfg;
    return server_.Start(cfg.bind_host, cfg.port,
                         [this](const HttpServerRequest& req) { return HandleRequest(req); });
}

void WebApiController::Stop() noexcept { server_.Stop(); }

bool WebApiController::IsAuthorized(const HttpServerRequest& req) const noexcept {
    if (active_cfg_.api_token.empty()) {
        return false;
    }
    if (const auto auth = req.Header("authorization")) {
        constexpr std::string_view kPrefix = "Bearer ";
        if (auth->starts_with(kPrefix)) {
            return ConstantTimeEqual(auth->substr(kPrefix.size()), active_cfg_.api_token);
        }
    }
    if (const auto key = req.Header("x-api-key")) {
        return ConstantTimeEqual(*key, active_cfg_.api_token);
    }
    return false;
}

bool WebApiController::IsAllowedOrigin(const HttpServerRequest& req) const noexcept {
    const auto origin = req.Header("origin");
    if (!origin.has_value() || origin->empty()) {
        return true;
    }
    const auto host = req.Header("host");
    if (!host.has_value() || host->empty()) {
        return false;
    }
    return *origin == std::format("http://{}", *host) ||
           *origin == std::format("https://{}", *host);
}

HttpServerResponse WebApiController::HandleRequest(const HttpServerRequest& req) const {
    if (req.method == "GET" && (req.path == "/" || req.path == "/index.html")) {
        return HttpServerResponse{
            200,
            "OK",
            "text/html; charset=utf-8",
            std::string(kWebUiIndexHtml),
            {},
        };
    }

    if (req.method == "GET" && req.path == "/api/v1/health") {
        JsonObject o;
        o.emplace("ok", JsonValue{true});
        o.emplace("version", JsonValue{std::string(CoreVersion())});
        return JsonOk(JsonValue{std::move(o)});
    }

    if (!req.path.starts_with("/api/v1/")) {
        return JsonError(404, "Not Found", "Unknown endpoint");
    }

    if (!IsAllowedOrigin(req)) {
        return JsonError(403, "Forbidden", "Origin mismatch");
    }

    if (!IsAuthorized(req)) {
        return JsonError(401, "Unauthorized", "Missing or invalid API token");
    }

    const auto snap = session_.GetSnapshot();
    const auto settings = session_.CurrentSettings();

    if (req.method == "GET" && req.path == "/api/v1/status") {
        JsonObject o;
        o.emplace("version", JsonValue{std::string(CoreVersion())});
        o.emplace("listen_port", JsonValue{static_cast<std::int64_t>(snap->listen_port)});
        o.emplace("total_download_bps", JsonValue{snap->total_download_bps});
        o.emplace("total_upload_bps", JsonValue{snap->total_upload_bps});
        o.emplace("dht_nodes", JsonValue{static_cast<std::int64_t>(snap->dht_nodes)});
        o.emplace("alt_speed_active", JsonValue{snap->alt_speed_active});
        o.emplace("effective_download_limit_bps",
                  JsonValue{static_cast<std::int64_t>(snap->effective_download_limit_bps)});
        o.emplace("effective_upload_limit_bps",
                  JsonValue{static_cast<std::int64_t>(snap->effective_upload_limit_bps)});
        o.emplace("bound_interface", JsonValue{snap->bound_interface});
        o.emplace("kill_switch_active", JsonValue{snap->kill_switch_active});
        o.emplace("torrent_count", JsonValue{static_cast<std::int64_t>(snap->torrents.size())});
        JsonObject gs;
        gs.emplace("session_downloaded_bytes",
                   JsonValue{static_cast<std::int64_t>(snap->global_stats.session_downloaded_bytes)});
        gs.emplace("session_uploaded_bytes",
                   JsonValue{static_cast<std::int64_t>(snap->global_stats.session_uploaded_bytes)});
        gs.emplace("all_time_downloaded_bytes",
                   JsonValue{static_cast<std::int64_t>(snap->global_stats.all_time_downloaded_bytes)});
        gs.emplace("all_time_uploaded_bytes",
                   JsonValue{static_cast<std::int64_t>(snap->global_stats.all_time_uploaded_bytes)});
        gs.emplace("session_count",
                   JsonValue{static_cast<std::int64_t>(snap->global_stats.session_count)});
        o.emplace("global_stats", JsonValue{std::move(gs)});
        return JsonOk(JsonValue{std::move(o)});
    }

    if (req.method == "GET" && req.path == "/api/v1/settings") {
        JsonObject o;
        o.emplace("download_dir", JsonValue{settings.download_dir.string()});
        o.emplace("listen_port", JsonValue{static_cast<std::int64_t>(settings.listen_port)});
        o.emplace("download_limit_bps",
                  JsonValue{static_cast<std::int64_t>(settings.download_limit_bps)});
        o.emplace("upload_limit_bps",
                  JsonValue{static_cast<std::int64_t>(settings.upload_limit_bps)});
        o.emplace("alt_speed_enabled", JsonValue{settings.alt_speed.enabled});
        o.emplace("enable_dht", JsonValue{settings.enable_dht});
        o.emplace("enable_pex", JsonValue{settings.enable_pex});
        o.emplace("enable_lsd", JsonValue{settings.enable_lsd});
        o.emplace("default_auto_tmm", JsonValue{settings.default_auto_tmm});
        JsonArray cats;
        for (const auto& c : settings.categories) {
            cats.emplace_back(c.name);
        }
        o.emplace("categories", JsonValue{std::move(cats)});
        return JsonOk(JsonValue{std::move(o)});
    }

    if (req.method == "POST" && req.path == "/api/v1/limits") {
        auto body = ParseJson(req.body);
        if (!body || !body->IsObject()) {
            return JsonError(400, "Bad Request", "Expected JSON object");
        }
        const auto* obj = body->AsObject();
        std::optional<std::uint64_t> dl;
        std::optional<std::uint64_t> ul;
        if (const auto it = obj->find("download_limit_bps"); it != obj->end() && it->second.IsInt()) {
            dl = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
        }
        if (const auto it = obj->find("upload_limit_bps"); it != obj->end() && it->second.IsInt()) {
            ul = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *it->second.AsInt()));
        }
        if (dl.has_value() || ul.has_value()) {
            session_.SetGlobalRateLimits(dl, ul);
        }
        if (const auto it = obj->find("alt_speed_enabled"); it != obj->end() && it->second.IsBool()) {
            session_.SetAltSpeedEnabled(*it->second.AsBool());
        }
        JsonObject res;
        res.emplace("ok", JsonValue{true});
        return JsonOk(JsonValue{std::move(res)});
    }

    if (req.method == "GET" && req.path == "/api/v1/torrents") {
        const auto filter = req.QueryParam("filter");
        const auto q = req.QueryParam("q");
        std::string q_low;
        if (q.has_value()) {
            q_low.assign(*q);
            for (char& c : q_low) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        JsonArray arr;
        for (const auto& t : snap->torrents) {
            if (filter.has_value() && !filter->empty() && *filter != "all") {
                if (TorrentStateName(t.state) != *filter) {
                    continue;
                }
            }
            if (!q_low.empty()) {
                std::string name_low = t.name;
                for (char& c : name_low) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                if (name_low.find(q_low) == std::string::npos) {
                    continue;
                }
            }
            arr.emplace_back(TorrentSummaryToJson(t));
        }
        JsonObject o;
        o.emplace("torrents", JsonValue{std::move(arr)});
        return JsonOk(JsonValue{std::move(o)});
    }

    if (req.method == "POST" && req.path == "/api/v1/torrents") {
        auto body = ParseJson(req.body);
        if (!body || !body->IsObject()) {
            return JsonError(400, "Bad Request", "Expected JSON object");
        }
        const auto* obj = body->AsObject();
        std::filesystem::path save_path;
        std::string category;
        bool paused = false;
        if (const auto it = obj->find("save_path"); it != obj->end() && it->second.AsString()) {
            save_path = *it->second.AsString();
        }
        if (const auto it = obj->find("category"); it != obj->end() && it->second.AsString()) {
            category = *it->second.AsString();
        }
        if (const auto it = obj->find("paused"); it != obj->end() && it->second.AsBool()) {
            paused = *it->second.AsBool();
        }

        Result<TorrentId> added = MakeError(ErrorCode::InvalidArgument, "Missing magnet or torrent_base64");
        if (const auto it = obj->find("magnet");
            it != obj->end() && it->second.AsString() && !it->second.AsString()->empty()) {
            added = session_.AddMagnet(*it->second.AsString(), save_path, category, std::nullopt,
                                       paused);
        } else if (const auto b64 = obj->find("torrent_base64");
                   b64 != obj->end() && b64->second.AsString()) {
            auto bytes = DecodeBase64(*b64->second.AsString());
            if (!bytes.has_value()) {
                return JsonError(400, "Bad Request", "Invalid base64 payload");
            }
            added = session_.AddTorrentBytes(*bytes, save_path, {}, category, std::nullopt, paused);
        }
        if (!added) {
            return JsonError(400, "Bad Request", added.error().message);
        }
        JsonObject res;
        res.emplace("id", JsonValue{static_cast<std::int64_t>(*added)});
        return JsonOk(JsonValue{std::move(res)}, 201, "Created");
    }

    constexpr std::string_view kTorrentsPrefix = "/api/v1/torrents/";
    if (req.path.starts_with(kTorrentsPrefix)) {
        const std::string_view rest = std::string_view(req.path).substr(kTorrentsPrefix.size());
        const std::size_t slash = rest.find('/');
        const std::string_view id_str =
            (slash == std::string_view::npos) ? rest : rest.substr(0U, slash);
        const std::string_view action =
            (slash == std::string_view::npos) ? std::string_view{} : rest.substr(slash + 1U);
        const auto tid = ParseTorrentId(id_str);
        if (!tid.has_value()) {
            return JsonError(400, "Bad Request", "Invalid torrent ID");
        }

        const TorrentSnapshot* found = nullptr;
        for (const auto& t : snap->torrents) {
            if (t.id == *tid) {
                found = &t;
                break;
            }
        }
        if (found == nullptr) {
            return JsonError(404, "Not Found", "Torrent not found");
        }

        if (req.method == "GET" && action.empty()) {
            JsonObject o = TorrentSummaryToJson(*found);
            JsonArray files;
            for (const auto& f : found->files) {
                JsonObject fo;
                fo.emplace("path", JsonValue{f.relative_path});
                fo.emplace("length", JsonValue{static_cast<std::int64_t>(f.length)});
                fo.emplace("completed_bytes",
                           JsonValue{static_cast<std::int64_t>(f.completed_bytes)});
                fo.emplace("priority", JsonValue{static_cast<std::int64_t>(f.priority)});
                files.emplace_back(std::move(fo));
            }
            o.emplace("files", JsonValue{std::move(files)});

            JsonArray peers;
            for (const auto& p : found->peers) {
                JsonObject po;
                po.emplace("address", JsonValue{p.address});
                po.emplace("client", JsonValue{p.client});
                po.emplace("download_bps", JsonValue{p.download_bps});
                po.emplace("upload_bps", JsonValue{p.upload_bps});
                po.emplace("progress", JsonValue{p.progress});
                po.emplace("encrypted", JsonValue{p.encrypted});
                peers.emplace_back(std::move(po));
            }
            o.emplace("peers", JsonValue{std::move(peers)});

            JsonArray trackers;
            for (const auto& tr : found->trackers) {
                JsonObject to;
                to.emplace("url", JsonValue{tr.url});
                to.emplace("status", JsonValue{tr.status});
                to.emplace("seeders", JsonValue{static_cast<std::int64_t>(tr.seeders)});
                to.emplace("leechers", JsonValue{static_cast<std::int64_t>(tr.leechers)});
                trackers.emplace_back(std::move(to));
            }
            o.emplace("trackers", JsonValue{std::move(trackers)});

            JsonArray have;
            have.reserve(found->have_pieces.size());
            for (bool b : found->have_pieces) {
                have.emplace_back(b ? 1 : 0);
            }
            o.emplace("have_pieces", JsonValue{std::move(have)});
            return JsonOk(JsonValue{std::move(o)});
        }

        if (req.method == "DELETE" && action.empty()) {
            const auto del_q = req.QueryParam("delete_files");
            const bool del_files = del_q.has_value() && (*del_q == "true" || *del_q == "1");
            session_.RemoveTorrent(*tid, del_files);
            JsonObject res;
            res.emplace("ok", JsonValue{true});
            return JsonOk(JsonValue{std::move(res)});
        }

        if (req.method == "POST") {
            if (action == "pause") {
                session_.PauseTorrent(*tid);
            } else if (action == "resume") {
                session_.ResumeTorrent(*tid);
            } else if (action == "recheck") {
                session_.ForceRecheck(*tid);
            } else if (action == "reannounce") {
                session_.ForceReannounce(*tid);
            } else {
                return JsonError(404, "Not Found", "Unknown torrent action");
            }
            JsonObject res;
            res.emplace("ok", JsonValue{true});
            return JsonOk(JsonValue{std::move(res)});
        }

        if (req.method == "PATCH" && action.empty()) {
            auto body = ParseJson(req.body);
            if (!body || !body->IsObject()) {
                return JsonError(400, "Bad Request", "Expected JSON object");
            }
            const auto* obj = body->AsObject();
            if (const auto it = obj->find("category"); it != obj->end() && it->second.AsString()) {
                session_.SetTorrentCategory(*tid, *it->second.AsString());
            }
            if (const auto it = obj->find("sequential"); it != obj->end() && it->second.AsBool()) {
                session_.SetSequential(*tid, *it->second.AsBool());
            }
            if (const auto it = obj->find("first_last"); it != obj->end() && it->second.AsBool()) {
                session_.SetFirstLastPiecePriority(*tid, *it->second.AsBool());
            }
            if (const auto it = obj->find("super_seeding");
                it != obj->end() && it->second.AsBool()) {
                session_.SetSuperSeeding(*tid, *it->second.AsBool());
            }
            JsonObject res;
            res.emplace("ok", JsonValue{true});
            return JsonOk(JsonValue{std::move(res)});
        }
    }

    return JsonError(404, "Not Found", "Unknown endpoint");
}

} // namespace harbour
