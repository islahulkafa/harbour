# CLI reference

Use `harbour_cli` (`src/cli/main.cpp`) to download torrents/magnets or generate v1, v2, and hybrid `.torrent` files from the terminal.

## Download a torrent or magnet link

```text
harbour_cli download <torrent_file|magnet_uri> [--out <dir>] [--port <n>] [--seed-seconds <n>]
```

| Flag | Description |
| :--- | :--- |
| `<torrent_file\|magnet_uri>` | Path to a local `.torrent` file or a `magnet:?` URI (`btih` or `btmh`) |
| `--out <dir>` | Target download directory |
| `--port <n>` | Listening port for incoming peer connections |
| `--seed-seconds <n>` | Duration in seconds to keep seeding after download completes |

Example:

```powershell
./build-release/src/harbour_cli.exe download "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567" --out ./downloads --port 51413
```

## Create a torrent file

```text
harbour_cli create <source_path> --out <file.torrent> [--format hybrid|v2|v1] [--piece-length <bytes>] [--tracker <url>] [--private]
```

| Flag | Default | Description |
| :--- | :--- | :--- |
| `<source_path>` | Required | Source file or directory to hash |
| `--out <file.torrent>` | `<source_name>.torrent` | Output `.torrent` file path |
| `--format hybrid\|v2\|v1` | `hybrid` | Metadata format (`hybrid`, `v2`, or `v1`) |
| `--piece-length <bytes>` | `0` (auto) | Piece size in bytes (power of two; `0` selects automatically) |
| `--tracker <url>` | None | Announce tracker URL (repeatable; adds one tier per flag) |
| `--private` | `false` | Set `private = 1` to disable DHT, PEX, and LSD |

Example:

```powershell
./build-release/src/harbour_cli.exe create ./release-bundle --out ./release-bundle.torrent --format v2 --tracker https://tracker.example/announce --private
```

## Headless daemon & remote control

Run a headless BitTorrent session with the Web UI and `/api/v1/*` server enabled:

```text
harbour_cli daemon [--state-dir <dir>] [--download-dir <dir>] [--api-host <host>] [--api-port <n>] [--api-token <token>]
```

Control a running daemon or desktop instance (when Remote Web API is enabled in Settings -> Remote):

```text
harbour_cli status  [--host <url>] [--token <token>]
harbour_cli list    [--json] [--host <url>] [--token <token>]
harbour_cli add     <torrent_file|magnet_uri> [--out <dir>] [--category <cat>] [--paused] [--host <url>] [--token <token>]
harbour_cli pause   <id> [--host <url>] [--token <token>]
harbour_cli resume  <id> [--host <url>] [--token <token>]
harbour_cli remove  <id> [--delete-files] [--host <url>] [--token <token>]
harbour_cli limits  [--down <kib_s>] [--up <kib_s>] [--alt <on|off>] [--host <url>] [--token <token>]
```

`--host` defaults to `http://127.0.0.1:8080`, and `--token` defaults to `HARBOUR_API_TOKEN`.
