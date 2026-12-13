#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "api/json.hpp"
#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"
#include "tracker/http_client.hpp"

namespace {

std::string FormatRate(double bps) {
    if (bps >= 1048576.0) {
        return std::format("{:.2f} MiB/s", bps / 1048576.0);
    }
    if (bps >= 1024.0) {
        return std::format("{:.1f} KiB/s", bps / 1024.0);
    }
    return std::format("{:.0f} B/s", bps);
}

[[nodiscard]] int ParseIntOr(std::string_view sv, int fallback) noexcept {
    int out = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return (ec == std::errc{} && ptr == sv.data() + sv.size()) ? out : fallback;
}

void PrintUsage() {
    std::cout
        << "Usage:\n"
           "  harbour_cli download <torrent_file|magnet_uri> [--out <dir>] [--port <n>] [--seed-seconds <n>]\n"
           "  harbour_cli create <source_path> --out <file.torrent> [--format hybrid|v2|v1] "
           "[--piece-length <bytes>] [--tracker <url>] [--private]\n"
           "  harbour_cli daemon [--state-dir <dir>] [--download-dir <dir>] [--port <n>] "
           "[--api-host <ip>] [--api-port <n>] [--api-token <tok>]\n"
           "  harbour_cli status [--host <url>] [--token <tok>]\n"
           "  harbour_cli list [--host <url>] [--token <tok>] [--json]\n"
           "  harbour_cli add <magnet|torrent_file> [--out <dir>] [--category <cat>] [--paused] "
           "[--host <url>] [--token <tok>]\n"
           "  harbour_cli pause <id> [--host <url>] [--token <tok>]\n"
           "  harbour_cli resume <id> [--host <url>] [--token <tok>]\n"
           "  harbour_cli remove <id> [--delete-files] [--host <url>] [--token <tok>]\n"
           "  harbour_cli limits [--down <kbps>] [--up <kbps>] [--alt on|off] [--host <url>] "
           "[--token <tok>]\n";
}

std::atomic<bool> g_daemon_stop{false};

void OnSignal(int) noexcept { g_daemon_stop.store(true, std::memory_order_relaxed); }

std::string EncodeBase64(std::span<const std::byte> data) {
    static constexpr char kAlpha[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2U) / 3U) * 4U);
    for (std::size_t i = 0U; i < data.size(); i += 3U) {
        const std::uint32_t b0 = std::to_integer<std::uint8_t>(data[i]);
        const std::uint32_t b1 =
            (i + 1U < data.size()) ? std::to_integer<std::uint8_t>(data[i + 1U]) : 0U;
        const std::uint32_t b2 =
            (i + 2U < data.size()) ? std::to_integer<std::uint8_t>(data[i + 2U]) : 0U;
        const std::uint32_t triple = (b0 << 16U) | (b1 << 8U) | b2;
        out.push_back(kAlpha[(triple >> 18U) & 0x3FU]);
        out.push_back(kAlpha[(triple >> 12U) & 0x3FU]);
        out.push_back((i + 1U < data.size()) ? kAlpha[(triple >> 6U) & 0x3FU] : '=');
        out.push_back((i + 2U < data.size()) ? kAlpha[triple & 0x3FU] : '=');
    }
    return out;
}

struct RemoteOpts {
    std::string host{"http://127.0.0.1:8080"};
    std::string token;
};

RemoteOpts ParseRemoteOpts(int argc, char** argv, int start_idx) {
    RemoteOpts opts;
#ifdef _WIN32
    char* env_tok = nullptr;
    std::size_t env_len = 0U;
    if (_dupenv_s(&env_tok, &env_len, "HARBOUR_API_TOKEN") == 0 && env_tok != nullptr) {
        opts.token = env_tok;
        std::free(env_tok);
    }
#else
    if (const char* env_tok = std::getenv("HARBOUR_API_TOKEN"); env_tok != nullptr) {
        opts.token = env_tok;
    }
#endif
    for (int i = start_idx; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--host" && i + 1 < argc) {
            opts.host = argv[++i];
        } else if (arg == "--token" && i + 1 < argc) {
            opts.token = argv[++i];
        }
    }
    while (!opts.host.empty() && opts.host.back() == '/') {
        opts.host.pop_back();
    }
    return opts;
}

int CallRemote(const RemoteOpts& opts, std::string_view method, std::string_view path,
               std::string_view json_body, harbour::HttpResponse& out_resp) {
    std::vector<std::pair<std::string, std::string>> headers{
        {"Connection", "close"},
    };
    if (!opts.token.empty()) {
        headers.emplace_back("Authorization", "Bearer " + opts.token);
    }
    if (!json_body.empty()) {
        headers.emplace_back("Content-Type", "application/json");
    }
    const std::string url = opts.host + std::string(path);
    auto res = harbour::HttpClient::Request(
        method, url, headers,
        std::as_bytes(std::span<const char>(json_body.data(), json_body.size())));
    if (!res) {
        std::cerr << "Request failed: " << res.error().ToString() << '\n';
        return 1;
    }
    out_resp = std::move(*res);
    if (out_resp.status_code >= 400) {
        const std::string_view body_sv(reinterpret_cast<const char*>(out_resp.body.data()),
                                       out_resp.body.size());
        std::cerr << "HTTP " << out_resp.status_code << ": " << body_sv << '\n';
        return 1;
    }
    return 0;
}

int RunDaemon(int argc, char** argv) {
    harbour::SessionSettings settings;
    settings.download_dir = std::filesystem::current_path() / "downloads";
    settings.web_api.enabled = true;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--state-dir" && i + 1 < argc) {
            settings.state_dir = argv[++i];
        } else if (arg == "--download-dir" && i + 1 < argc) {
            settings.download_dir = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            settings.listen_port = static_cast<std::uint16_t>(ParseIntOr(argv[++i], 51413));
        } else if (arg == "--api-host" && i + 1 < argc) {
            settings.web_api.bind_host = argv[++i];
        } else if (arg == "--api-port" && i + 1 < argc) {
            settings.web_api.port = static_cast<std::uint16_t>(ParseIntOr(argv[++i], 8080));
        } else if (arg == "--api-token" && i + 1 < argc) {
            settings.web_api.api_token = argv[++i];
        }
    }
    if (settings.web_api.api_token.empty()) {
        settings.web_api.api_token = harbour::GenerateRandomApiToken();
    }

    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    harbour::Session session(settings);
    if (auto res = session.Start(); !res) {
        std::cerr << "Failed to start daemon: " << res.error().ToString() << '\n';
        return 1;
    }
    std::cout << "Harbour daemon listening on http://" << settings.web_api.bind_host << ":"
              << session.WebApiPort() << "\nAPI token: " << settings.web_api.api_token << '\n'
              << std::flush;

    while (!g_daemon_stop.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    session.Stop();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    if (argc >= 2) {
        const std::string_view cmd(argv[1]);
        if (cmd == "daemon") {
            return RunDaemon(argc, argv);
        }
        if (cmd == "status") {
            const auto opts = ParseRemoteOpts(argc, argv, 2);
            harbour::HttpResponse resp;
            if (CallRemote(opts, "GET", "/api/v1/status", {}, resp) != 0) {
                return 1;
            }
            const std::string_view sv(reinterpret_cast<const char*>(resp.body.data()),
                                      resp.body.size());
            auto json = harbour::ParseJson(sv);
            if (!json || !json->AsObject()) {
                std::cout << sv << '\n';
                return 0;
            }
            const auto* o = json->AsObject();
            auto get_num = [o](std::string_view k) -> double {
                if (const auto it = o->find(k); it != o->end() && it->second.AsNumber()) {
                    return *it->second.AsNumber();
                }
                return 0.0;
            };
            auto get_int = [o](std::string_view k) -> std::int64_t {
                if (const auto it = o->find(k); it != o->end() && it->second.AsInt()) {
                    return *it->second.AsInt();
                }
                return 0;
            };
            std::cout << std::format("Torrents: {}  Port: {}  DHT: {}  DL: {}  UL: {}\n",
                                     get_int("torrent_count"), get_int("listen_port"),
                                     get_int("dht_nodes"), FormatRate(get_num("total_download_bps")),
                                     FormatRate(get_num("total_upload_bps")));
            return 0;
        }
        if (cmd == "list") {
            const auto opts = ParseRemoteOpts(argc, argv, 2);
            bool raw_json = false;
            for (int i = 2; i < argc; ++i) {
                if (std::string_view(argv[i]) == "--json") {
                    raw_json = true;
                }
            }
            harbour::HttpResponse resp;
            if (CallRemote(opts, "GET", "/api/v1/torrents", {}, resp) != 0) {
                return 1;
            }
            const std::string_view sv(reinterpret_cast<const char*>(resp.body.data()),
                                      resp.body.size());
            if (raw_json) {
                std::cout << sv << '\n';
                return 0;
            }
            auto json = harbour::ParseJson(sv);
            if (!json || !json->AsObject()) {
                return 1;
            }
            const auto it = json->AsObject()->find("torrents");
            if (it == json->AsObject()->end() || !it->second.AsArray()) {
                return 0;
            }
            for (const auto& item : *it->second.AsArray()) {
                const auto* t = item.AsObject();
                if (t == nullptr) {
                    continue;
                }
                const auto id = t->at("id").AsInt().value_or(0);
                const auto* name = t->at("name").AsString();
                const auto* state = t->at("state").AsString();
                const double prog = t->at("progress").AsNumber().value_or(0.0) * 100.0;
                const double dl = t->at("download_bps").AsNumber().value_or(0.0);
                const double ul = t->at("upload_bps").AsNumber().value_or(0.0);
                std::cout << std::format("[{}] {:5.1f}% {:14} DL {} UL {}  {}\n", id, prog,
                                         state ? *state : "", FormatRate(dl), FormatRate(ul),
                                         name ? *name : "");
            }
            return 0;
        }
        if (cmd == "add" && argc >= 3) {
            const auto opts = ParseRemoteOpts(argc, argv, 3);
            const std::string target = argv[2];
            harbour::JsonObject payload;
            for (int i = 3; i < argc; ++i) {
                const std::string_view arg(argv[i]);
                if (arg == "--out" && i + 1 < argc) {
                    payload.emplace("save_path", harbour::JsonValue{argv[++i]});
                } else if (arg == "--category" && i + 1 < argc) {
                    payload.emplace("category", harbour::JsonValue{argv[++i]});
                } else if (arg == "--paused") {
                    payload.emplace("paused", harbour::JsonValue{true});
                }
            }
            if (target.starts_with("magnet:")) {
                payload.emplace("magnet", harbour::JsonValue{target});
            } else {
                std::ifstream in(target, std::ios::binary | std::ios::ate);
                if (!in) {
                    std::cerr << "Cannot open file: " << target << '\n';
                    return 1;
                }
                const auto sz = static_cast<std::size_t>(in.tellg());
                in.seekg(0);
                std::vector<std::byte> bytes(sz);
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
                payload.emplace("torrent_base64", harbour::JsonValue{EncodeBase64(bytes)});
            }
            harbour::HttpResponse resp;
            if (CallRemote(opts, "POST", "/api/v1/torrents",
                           harbour::SerializeJson(harbour::JsonValue{std::move(payload)}),
                           resp) != 0) {
                return 1;
            }
            std::cout << std::string_view(reinterpret_cast<const char*>(resp.body.data()),
                                          resp.body.size())
                      << '\n';
            return 0;
        }
        if ((cmd == "pause" || cmd == "resume") && argc >= 3) {
            const auto opts = ParseRemoteOpts(argc, argv, 3);
            harbour::HttpResponse resp;
            return CallRemote(opts, "POST",
                              std::format("/api/v1/torrents/{}/{}", argv[2], cmd), "{}", resp);
        }
        if (cmd == "remove" && argc >= 3) {
            const auto opts = ParseRemoteOpts(argc, argv, 3);
            bool del = false;
            for (int i = 3; i < argc; ++i) {
                if (std::string_view(argv[i]) == "--delete-files") {
                    del = true;
                }
            }
            harbour::HttpResponse resp;
            return CallRemote(
                opts, "DELETE",
                std::format("/api/v1/torrents/{}?delete_files={}", argv[2], del ? "true" : "false"),
                {}, resp);
        }
        if (cmd == "limits") {
            const auto opts = ParseRemoteOpts(argc, argv, 2);
            harbour::JsonObject payload;
            for (int i = 2; i < argc; ++i) {
                const std::string_view arg(argv[i]);
                if (arg == "--down" && i + 1 < argc) {
                    payload.emplace("download_limit_bps",
                                    harbour::JsonValue{static_cast<std::int64_t>(
                                                           ParseIntOr(argv[++i], 0)) *
                                                       1024LL});
                } else if (arg == "--up" && i + 1 < argc) {
                    payload.emplace("upload_limit_bps",
                                    harbour::JsonValue{static_cast<std::int64_t>(
                                                           ParseIntOr(argv[++i], 0)) *
                                                       1024LL});
                } else if (arg == "--alt" && i + 1 < argc) {
                    const std::string_view v(argv[++i]);
                    payload.emplace("alt_speed_enabled",
                                    harbour::JsonValue{v == "on" || v == "1" || v == "true"});
                }
            }
            harbour::HttpResponse resp;
            return CallRemote(opts, "POST", "/api/v1/limits",
                              harbour::SerializeJson(harbour::JsonValue{std::move(payload)}),
                              resp);
        }
    }

    if (argc >= 3 && std::string_view(argv[1]) == "create") {
        harbour::TorrentCreateOptions opts;
        std::filesystem::path out_file;
        for (int i = 3; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--out" && i + 1 < argc) {
                out_file = argv[++i];
            } else if (arg == "--format" && i + 1 < argc) {
                const std::string_view fmt(argv[++i]);
                if (fmt == "v1") opts.version = harbour::TorrentVersion::V1;
                else if (fmt == "v2") opts.version = harbour::TorrentVersion::V2;
                else opts.version = harbour::TorrentVersion::Hybrid;
            } else if (arg == "--piece-length" && i + 1 < argc) {
                opts.piece_length = static_cast<std::uint32_t>(ParseIntOr(argv[++i], 0));
            } else if (arg == "--tracker" && i + 1 < argc) {
                opts.tracker_tiers.push_back(std::vector<std::string>{argv[++i]});
            } else if (arg == "--private") {
                opts.is_private = true;
            } else {
                PrintUsage();
                return 1;
            }
        }
        opts.source_path = argv[2];
        if (out_file.empty()) {
            out_file = opts.source_path.filename().string() + ".torrent";
        }
        auto bytes = harbour::CreateTorrentBytes(opts);
        if (!bytes) {
            std::cerr << "Failed to create torrent: " << bytes.error().ToString() << '\n';
            return 1;
        }
        std::ofstream fout(out_file, std::ios::binary | std::ios::trunc);
        if (!fout) {
            std::cerr << "Failed to open output file: " << out_file.string() << '\n';
            return 1;
        }
        fout.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        std::cout << "Created " << out_file.string() << " (" << bytes->size() << " bytes)\n";
        return 0;
    }

    if (argc < 3 || std::string_view(argv[1]) != "download") {
        PrintUsage();
        return 1;
    }

    const std::string target = argv[2];
    harbour::SessionSettings settings;
    settings.download_dir = std::filesystem::current_path() / "downloads";
    int seed_seconds = 0;

    for (int i = 3; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--out" && i + 1 < argc) {
            settings.download_dir = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            settings.listen_port = static_cast<std::uint16_t>(ParseIntOr(argv[++i], 51413));
        } else if (arg == "--seed-seconds" && i + 1 < argc) {
            seed_seconds = ParseIntOr(argv[++i], 0);
        } else if (arg == "--tcp") {
            settings.transport_mode = harbour::TransportMode::TcpOnly;
        } else if (arg == "--no-mse") {
            settings.encryption = harbour::EncryptionPolicy::Disable;
        } else {
            PrintUsage();
            return 1;
        }
    }

    harbour::Session session(settings);
    if (auto r = session.Start(); !r) {
        std::cerr << "Failed to start session: " << r.error().ToString() << '\n';
        return 1;
    }

    harbour::Result<harbour::TorrentId> tid = harbour::MakeError(
        harbour::ErrorCode::InvalidArgument,
        "Unset"
    );
    if (std::string_view(target).starts_with("magnet:?")) {
        tid = session.AddMagnet(target, settings.download_dir);
    } else {
        tid = session.AddTorrentFile(target, settings.download_dir);
    }
    if (!tid) {
        std::cerr << "Failed to add torrent: " << tid.error().ToString() << '\n';
        session.Stop();
        return 1;
    }

    std::optional<std::chrono::steady_clock::time_point> seed_start;
    while (true) {
        const auto snap = session.GetSnapshot();
        if (!snap->torrents.empty()) {
            const auto& t = snap->torrents.front();
            std::string tr_info = "none";
            if (!t.trackers.empty()) {
                tr_info = t.trackers[0].status + " (" + std::to_string(t.trackers[0].seeders) + "/" +
                    std::to_string(t.trackers[0].leechers) + ")";
            }
            std::cout << std::format(
                "\r[{}] {:5.1f}% | DL {} | UL {} | Peers {} | Tr: {}   ",
                t.name,
                t.progress * 100.0,
                FormatRate(t.download_bps),
                FormatRate(t.upload_bps),
                t.connected_peers,
                tr_info
            ) << std::flush;

            if (t.state == harbour::TorrentState::Seeding) {
                if (!seed_start.has_value()) {
                    seed_start = std::chrono::steady_clock::now();
                }
                if (std::chrono::steady_clock::now() - *seed_start >=
                    std::chrono::seconds(seed_seconds)) {
                    std::cout << "\nDownload complete.\n";
                    break;
                }
            } else if (t.state == harbour::TorrentState::Error) {
                std::cerr << "\nError: " << t.error_message << '\n';
                session.Stop();
                return 1;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    session.Stop();
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "Fatal error: " << ex.what() << '\n';
    return 1;
  } catch (...) {
    std::cerr << "Fatal unknown error\n";
    return 1;
  }
}
