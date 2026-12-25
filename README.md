# Harbour

![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square)
![Platform](https://img.shields.io/badge/Platform-Windows-0078D6?style=flat-square)
![Renderer](https://img.shields.io/badge/Renderer-Skia%20%2B%20D3D12-006C4C?style=flat-square)
![License](https://img.shields.io/badge/License-GPL--3.0--or--later-blue?style=flat-square)

A native C++23 BitTorrent client for Windows featuring a Direct3D 12 + Skia GPU-accelerated desktop UI and a standalone CLI.
Built from scratch without libtorrent, combining BEP 52 BitTorrent v2/hybrid support, uTP/MSE transport, and zero-dependency core networking.

---

## Key Capabilities

- **BitTorrent v1, v2 & Hybrid (BEP 3 / BEP 52 / BEP 53)**: SHA-1 and SHA-256 Merkle tree piece verification, `btih` + `urn:btmh:1220...` magnet links with `so=` file selection, virtual pad-file handling, super-seeding, and block-level corruption recovery.
- **Transport & Privacy**: TCP, uTP (BEP 29) with automatic TCP fallback, uTP holepunching (BEP 55), MSE/RC4 stream encryption, SOCKS5 and HTTP CONNECT proxies with strict leak guard (`udp://` trackers are skipped neutrally over HTTP proxy), VPN interface binding with kill switch, and `.p2p` / `.dat` / CIDR IP blocklists.
- **Peer & Tracker Discovery**: HTTP/HTTPS (with `gzip`/`deflate` support) and UDP trackers (BEP 15) with scrape support, Mainline DHT (BEP 5 / BEP 32 / BEP 33 scrapes / BEP 42 security / BEP 43), PEX (BEP 11), Local Service Discovery (BEP 14), UPnP/NAT-PMP, and HTTP WebSeeds (BEP 19 with backoff).
- **Desktop Workflow & Automation**: Classic multi-pane desktop UI (Yoga Flexbox + Skia + D3D12) with Light/Dark themes, categories, tags, Auto-TMM relocation, RSS feed/rule downloader, watch folders, `.!hb` incomplete staging, queueing, Alt-Speed scheduler, lifetime statistics, post-download power actions, and fast-resume persistence.
- **Torznab search**: [Search Prowlarr or Jackett](docs/configuration.md#torznab-search) with `Ctrl+K`, filter and sort locally, copy magnets or double-click to download.
- **Windows desktop**: [Run in portable mode](docs/configuration.md#windows-desktop), opt into login startup or clipboard magnet prompts, track progress from the taskbar, reorder or auto-fit table columns, and filter/sort inspector tabs. Right-click the torrent header to show dates, availability, tags or save paths.

---

## Download & Install

Prebuilt Windows x64 binaries are published on the [GitHub Releases](https://github.com/islahulkafa/harbour/releases) page:

- **Installer (`harbour-<version>-win64-setup.exe`)**: Installs `harbour.exe`, `harbour_cli.exe`, Start Menu shortcuts, optional Desktop shortcut, `.torrent` file association, and `magnet:` URI handler.
- **Portable (`harbour-<version>-win64-portable.zip`)**: Extract anywhere and run `harbour.exe` with the bundled `portable.flag` so all state stays in `./state` beside the executable.

**Runtime requirement**: Windows 10/11 (x64) with Direct3D 12 support and the [Microsoft Visual C++ 2015-2022 Redistributable (x64)](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist) (already present on most Windows systems).

---

## Quickstart

### Prerequisites

- Windows 10/11 (x64)
- Clang / LLVM, CMake 3.25+, Ninja, and Python 3 (for Skia dependency sync)

> [!NOTE]
> Harbour links against a local static `skia.lib` built inside `third_party/skia`. Run `scripts/bootstrap-skia.ps1` once after cloning submodules before configuring CMake.

### Clone & Build

```powershell
git clone --recursive https://github.com/islahulkafa/harbour.git
cd harbour

# Bootstrap Skia dependencies and build skia.lib (Debug + Release)
./scripts/bootstrap-skia.ps1

# Configure and build Debug
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build

# Run unit and integration tests
ctest --test-dir build --output-on-failure

# Configure and build Release
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

### Run

```powershell
# Launch the GPU-accelerated desktop client
./build-release/src/harbour.exe

# Download a torrent or magnet link via CLI
./build-release/src/harbour_cli.exe download "magnet:?xt=urn:btih:..." --out ./downloads

# Create a Hybrid (v1 + v2) .torrent file
./build-release/src/harbour_cli.exe create ./my-folder --out ./my-folder.torrent --format hybrid --tracker https://tracker.example/announce
```

---

## Architecture

```mermaid
flowchart LR
    UI["Desktop UI (Win32 + D3D12 + Skia + Yoga)"] --> Session["Session Coordinator"]
    CLI["harbour_cli"] --> Session
    Session --> Torrent["TorrentSession (V1 / V2 / Hybrid)"]
    Torrent --> Swarm["PiecePicker, Choker & RateLimiter"]
    Torrent --> Transport["TCP / uTP / MSE / SOCKS5"]
    Torrent --> Discovery["Trackers (HTTP/UDP), DHT, PEX & LSD"]
    Torrent --> Storage["DiskManager & SHA-1 / SHA-256 Merkle Engine"]
```

---

## CLI Reference

<details>
<summary><strong>View harbour_cli commands and flags</strong></summary>

### `harbour_cli download`

```text
harbour_cli download <torrent_file|magnet_uri> [--out <dir>] [--port <n>] [--seed-seconds <n>]
```

| Flag | Description |
| :--- | :--- |
| `--out <dir>` | Target download directory |
| `--port <n>` | Listening port for incoming peer connections |
| `--seed-seconds <n>` | Duration in seconds to keep seeding after completion |

### `harbour_cli create`

```text
harbour_cli create <source_path> --out <file.torrent> [--format hybrid|v2|v1] [--piece-length <bytes>] [--tracker <url>] [--private]
```

| Flag | Description |
| :--- | :--- |
| `--out <file.torrent>` | Output `.torrent` file path |
| `--format hybrid\|v2\|v1` | Torrent metadata format (defaults to `hybrid`) |
| `--piece-length <bytes>` | Explicit piece size in bytes (power of two; `0` for auto) |
| `--tracker <url>` | Add an announce tracker URL (repeatable) |
| `--private` | Mark torrent as private (disables DHT, PEX, and LSD) |

</details>

---

## Documentation

- [Changelog](CHANGELOG.md) — Release history and notable changes
- [Getting Started](docs/getting-started.md) — Submodules, Skia bootstrap, Debug/Release/Sanitizer builds, packaging, and running tests
- [Architecture](docs/architecture.md) — Module data flow, BEP 52 v1/v2/Hybrid lifecycle, and D3D12 + Skia UI pipeline
- [Configuration](docs/configuration.md) — State directory, `SessionSettings`, proxy/blocklist, queue, and Alt-Speed defaults
- [CLI Reference](docs/cli-reference.md) — `harbour_cli download` and `create`

---

## License

Harbour is licensed under the [GNU General Public License v3.0 or later](LICENSE) (`GPL-3.0-or-later`).
