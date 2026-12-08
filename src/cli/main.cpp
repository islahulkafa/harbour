#include <charconv>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#include "session/session.hpp"
#include "torrent/torrent_creator.hpp"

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
    std::cout << "Usage:\n"
                 "  harbour_cli download <torrent_file|magnet_uri> [--out <dir>] [--port <n>] [--seed-seconds <n>]\n"
                 "  harbour_cli create <source_path> --out <file.torrent> [--format hybrid|v2|v1] "
                 "[--piece-length <bytes>] [--tracker <url>] [--private]\n";
}

} // namespace

int main(int argc, char** argv) {
  try {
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
