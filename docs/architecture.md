# Harbour architecture

This document explains how Harbour coordinates BitTorrent v1/v2/Hybrid transfers, transport fallback, piece storage, and the Direct3D 12 + Skia desktop UI.

## Module data flow

```mermaid
flowchart LR
    UI["Desktop UI (Win32 + D3D12 + Skia + Yoga)"] --> Session["Session Coordinator"]
    CLI["harbour_cli"] --> Session
    Session --> Torrent["TorrentSession (V1 / V2 / Hybrid)"]
    Torrent --> Swarm["PiecePicker, Choker, RateLimiter"]
    Torrent --> Transport["TCP, uTP (BEP 29), MSE/RC4, SOCKS5"]
    Torrent --> Discovery["Trackers (HTTP/UDP), DHT (BEP 5), PEX, LSD"]
    Torrent --> Storage["DiskManager & SHA-1 / SHA-256 Merkle Engine"]
    Torrent --> Rust["harbour_core_rs (Codecs, Parsers, Crypto)"]
```

## C++ and Rust boundary

The C++ session and transport layers own socket and DNS I/O, scheduling, Windows paths, and the public application types. Pure data codecs are implemented in `harbour_core_rs`, which forbids unsafe code. `harbour_ffi` exposes a C ABI, contains pointer conversion and panic handling, and exports the free functions used by C++ RAII wrappers.

Rust owns torrent metadata and fast-resume serialization, magnets, bencode, peer wire and extensions, uTP, DHT KRPC, tracker messages, HTTP response framing, SOCKS5 and HTTP CONNECT framing, LAN discovery, NAT-PMP, and SSDP/UPnP description parsing. It also handles IP filters and RSS/Torznab XML. Win32 path conversion, metadata fetching, PEX delta state, port-mapping I/O, and proxy DNS resolution remain in C++.

Torrent export preserves the original encoded `info` dictionary exactly. Fast-resume files retain their existing schema; only excessive piece counts not backed by the supplied bitfield are rejected to limit allocation. The C++ libFuzzer harnesses include offline parser entry points and seed corpora; the standard fuzz build instruments the harnesses, not the Rust static library. The Rust workspace tests exercise the codecs directly.

Auxiliary Rust codecs decode peer client names, GitHub release JSON (using `serde_json`), release tags and notes, and the single-instance argument payload. The headless `harbour_ui_layout` target delegates update and IPC codecs to Rust; update requests, UI rendering, and Windows message handling stay in C++. The IPC wire layout is unchanged for complete messages: little-endian counts and lengths, capped at 64 KiB. Oversize argument lists encode only the whole prefix that fits; decoders reject trailing bytes.

## Session and transfer lifecycle

`Session` (`src/session/`) owns global settings, watch-folder polling, the Alt-Speed scheduler, RSS feed/rule automation (`src/session/rss_engine.hpp`), VPN interface binding with kill-switch enforcement, IP blocklist state, lifetime statistics (`src/session/session_stats.hpp`), and active `TorrentSession` instances:

1. **Metadata ingestion**: Torrents enter via `.torrent` files (`src/torrent/torrent_meta.cpp`), magnet links (`src/torrent/magnet_uri.cpp`), watch folders, RSS rules, or single-instance IPC forwarding (`src/ui/layout/ipc_codec.hpp`).
2. **BitTorrent v1, v2, and Hybrid (BEP 52)**: `TorrentSession` tracks `TorrentVersion` (`V1`, `V2`, `Hybrid`). Hybrid torrents announce and accept peers on both the v1 SHA-1 and v2 SHA-256 `info_hash` swarms while deduplicating connected peers by peer ID / endpoint.
3. **Peer transport and privacy**: `PeerConnection` negotiates optional MSE/RC4 encryption (`src/crypto/`), BEP 10 `yourip`/`reqq`, uTP (`BEP 29`) with automatic TCP fallback and BEP 55 holepunching (`src/net/`), dedicated IPv4/IPv6 listeners (`IPV6_V6ONLY`) optionally pinned to a network interface via `EvaluateBindInterface`, dual-stack DHT (`src/dht/` with BEP 32 `nodes6`, BEP 42 IP-bound Node IDs & subnet caps, BEP 33 bloom scrapes, BEP 43 read-only queries, and `dht_state.bencode` persistence), PEX (`added`/`added6`), parallel per-tracker HTTP/UDP announce and scrape (`src/tracker/` with gzip/deflate HTTP support), or SOCKS5 / HTTP CONNECT proxy routing (`src/net/socks5.*`, `src/net/http_proxy.*`, `src/peer/http_proxy_transport.*`) with strict leak guard. Because HTTP CONNECT is TCP-only, `udp://` tracker announces and scrapes return `ErrorCode::Unsupported` (`kUdpViaHttpProxySkipped`) with no DNS/socket I/O, no error styling, and no failure backoff. Peer client names are decoded via `DecodePeerClientName` (`src/peer/peer_client_id.*`).
4. **Piece selection and choking**: `PiecePicker` selects rarest-first pieces (with optional sequential and first/last piece priority) and transitions to endgame mode near completion; `SuperSeeder` (`src/swarm/super_seeder.hpp`) manages initial-seed piece offers; `Choker` manages optimistic unchoking and upload slot allocation; `RateLimiter` enforces global, per-torrent, and Alt-Speed token buckets.
5. **Storage and verification**: `PieceMapper` maps multi-file offsets while skipping virtual BEP 47/52 pad files (`pad_file` slices never materialize on disk). `DiskManager` coalesces adjacent writes on a serialized I/O thread, caches blocks, and dispatches SHA-1 (v1) or SHA-256 Merkle tree piece verification (`src/crypto/merkle_tree.hpp`) and full-torrent rechecks to a parallel `hash_pool_`, requesting 16 KiB block hashes (`HashRequest` / `Hashes`) for block-level recovery on corruption. Auto-TMM relocates files automatically when torrent categories change.
6. **Snapshot synchronization**: `Session` publishes immutable `SessionSnapshot` objects (`src/session/snapshot.hpp`) and wakes the Win32 UI thread via `PostWake()` without blocking network loops.
7. **Torznab search**: `SearchEngine` runs one desktop search per session. It fans requests out to at most eight workers, discards stale generations, and deduplicates by infohash. Snapshots omit indexer keys and download URLs. The engine resolves result IDs when adding transfers.

## Desktop UI rendering pipeline

`HarbourApp` (`src/ui/app.hpp`, `src/ui/app*.cpp`) renders directly on Windows using Win32, Direct3D 12, Skia (`SK_GANESH`, `SK_DIRECT3D`), and Yoga Flexbox:

- **Layout**: `YogaNode` (`src/ui/layout/yoga_node.hpp`) computes bounding boxes for the menu bar, toolbar, collapsible sidebar, torrent table, splitter, 5-tab bottom inspector, and status bar.
- **Dialogs**: Secondary modal hosts (`SettingsDialog`, `AddTorrentDialog`, `CreateTorrentDialog`, `TorrentOptionsDialog`, `LabelDialog`, `RemoveTorrentDialog`, `RssDialog`, `SearchDialog`, `StatisticsDialog`, `UpdateDialog`, `AboutDialog` under `src/ui/dialogs/`) run on owned `Win32Window` + `D3D12SkiaBackend` instances (`src/ui/platform/`).
- **State persistence**: Window placement, splitter height, sidebar/inspector visibility, and 17-column widths/visibility/order (12 visible by default) persist atomically in `UiState` (`src/ui/layout/ui_state.hpp`).
