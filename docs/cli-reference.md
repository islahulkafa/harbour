# CLI reference

Use `harbour_cli` (`src/cli/main.cpp`) to download torrents/magnets or generate v1, v2, and hybrid `.torrent` files from the terminal.

## Download a torrent or magnet link

```text
harbour_cli download <torrent_file|magnet_uri> [--out <dir>] [--port <n>] [--seed-seconds <n>] [--tcp] [--no-mse]
```

| Flag | Description |
| :--- | :--- |
| `<torrent_file\|magnet_uri>` | Path to a local `.torrent` file or a `magnet:?` URI (`btih` or `btmh`) |
| `--out <dir>` | Target download directory |
| `--port <n>` | Listening port for incoming peer connections |
| `--seed-seconds <n>` | Duration in seconds to keep seeding after download completes |
| `--tcp` | Force TCP-only transport (`TransportMode::TcpOnly`) |
| `--no-mse` | Disable MSE/RC4 encryption (`EncryptionPolicy::Disable`) |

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
