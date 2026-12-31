# Changelog

All notable changes to Harbour are documented in this file.

## [0.0.2] - 2026-12-31

### Added
- **Rust Core & Codec Workspace (`rust/`)**: Migrated bencode, compression, crypto, torrent metadata, magnets, fast-resume, peer/extension/uTP/KRPC/tracker/HTTP/proxy/LAN codecs, URL/IP-filter/RSS/Torznab parsers, update checker, peer client IDs, and single-instance IPC framing to safe Rust (`#![forbid(unsafe_code)]`) behind a panic-safe `harbour_ffi` staticlib.
- **Privacy, Proxy & Completion Controls**: Expanded privacy/proxy/preallocation options and added post-download completion actions.
- **RSS & About Dialog**: Enhanced the RSS UI with temporary download error details on failure, and redesigned the About Harbour dialog with clickable shipped-library license views.

### Changed
- Hardened HTTP proxy handling, storage/tracker integration tests, and loopback seeder readiness checks.
- Upgraded CI and Release workflows to LLVM 22+ and updated README and documentation for the current codebase.

## [0.0.1] - 2026-12-16

Initial public release of Harbour, a native Windows C++23 BitTorrent client built with Direct3D 12, Skia, and Yoga Flexbox.

### Added
- **BitTorrent Engine (BEP 3, BEP 52, BEP 53)**: Full v1, v2, and hybrid torrent support with SHA-1 and SHA-256 Merkle tree piece verification, virtual pad-file skipping, super-seeding, block-level corruption recovery, and `btih` / `urn:btmh:1220...` magnet links with `so=` file selection.
- **Transport and Privacy**: TCP and uTP (BEP 29) transport with automatic fallback, uTP holepunching (BEP 55), MSE/RC4 stream encryption, SOCKS5 proxy with strict leak guard, network interface binding with kill switch, and `.p2p` / `.dat` / CIDR IP blocklists.
- **Discovery and Connectivity**: HTTP/HTTPS and UDP trackers (BEP 15) with scrape support, Mainline DHT (BEP 5, 32, 33, 42, 43), PEX (BEP 11), Local Service Discovery (BEP 14), UPnP/NAT-PMP port mapping, and HTTP WebSeeds (BEP 19).
- **Desktop UI**: Multi-pane Win32 + Direct3D 12 + Skia UI with Light/Dark/System themes, customizable/reorderable columns, categories, tags, Auto-TMM relocation, piece availability heatmap, live throughput chart, Peers/Trackers/HTTP Sources/Content/Log inspector, and system tray integration.
- **Automation and Search**: Torznab search dialog (`Ctrl+K`) for Prowlarr/Jackett with local filtering/sorting, RSS feed and rule auto-downloader, watch folders, `.!hb` incomplete file staging, queueing, Alt-Speed scheduler, and DPAPI encryption for stored proxy/indexer secrets.
- **Windows Integration and Packaging**: Portable mode (`--portable` / `portable.flag`), startup with Windows (`--minimized`), clipboard magnet monitoring, taskbar progress, crash minidumps with redacted session logs, Inno Setup 7 Windows installer (`harbour-0.0.1-win64-setup.exe`), portable ZIP, and standalone `harbour_cli.exe`.
