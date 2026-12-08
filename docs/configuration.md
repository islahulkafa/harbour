# Configuration and persistence

Harbour persists session settings, fast-resume files, and UI layout state under the application state directory without external config dependencies.

## State directory location

By default on Windows, the desktop client stores runtime state under `%LOCALAPPDATA%\Harbour\state` (falling back to `./state` if `LOCALAPPDATA` is unset).

| Artifact | Purpose | Source |
| :--- | :--- | :--- |
| Session settings | Download path, port, limits, proxy, categories, tags, watch folders | `src/session/settings.hpp` |
| Fast-resume data | Verified piece bitfields, file priorities, v2 piece layers, stats | `src/torrent/resume_data.hpp` |
| DHT routing cache | Persisted DHT node ID and IPv4/IPv6 contacts (`dht_state.bencode`) | `src/dht/dht_node.hpp` |
| UI layout state | Window coordinates, maximized flag, split height, sidebar/inspector state, columns | `src/ui/layout/ui_state.hpp` |

## Session settings reference

<details>
<summary><strong>View SessionSettings defaults and options</strong></summary>

| Setting | Default | Description |
| :--- | :--- | :--- |
| `download_dir` | `"downloads"` | Default save directory for new torrents |
| `listen_port` | `51413` | TCP/uTP listening port (`0` for ephemeral) |
| `max_connections_per_torrent` | `60` | Maximum peer connections per torrent |
| `max_global_connections` | `200` | Maximum peer connections across all torrents |
| `download_limit_bps` | `0` | Global download cap in bytes/sec (`0` = unlimited) |
| `upload_limit_bps` | `0` | Global upload cap in bytes/sec (`0` = unlimited) |
| `disk_cache_bytes` | `33554432` (32 MiB) | Disk read/write cache size in bytes |
| `encryption` | `Prefer` | MSE/RC4 policy (`Disable`, `Prefer`, `Require`) |
| `transport_mode` | `PreferUtp` | Transport preference (`PreferUtp`, `TcpOnly`, `UtpOnly`) |
| `enable_dht` | `true` | Enable Mainline DHT (BEP 5) |
| `enable_pex` | `true` | Enable Peer Exchange (BEP 11) |
| `enable_lsd` | `true` | Enable Local Service Discovery (BEP 14) |
| `enable_port_mapping` | `true` | Enable UPnP / NAT-PMP port mapping |
| `seed_ratio_limit` | `0.0` | Auto-pause ratio threshold (`0.0` = unlimited) |
| `seed_time_limit_minutes` | `0` | Auto-pause seed duration in minutes (`0` = unlimited) |
| `theme_mode` | `System` | UI theme (`System`, `Dark`, `Light`) |
| `close_to_tray` | `false` | Minimize to system tray instead of exiting on close |

</details>

## Proxy, blocklist, and automation defaults

<details>
<summary><strong>View ProxySettings, IpFilterSettings, QueueSettings, and AltSpeedSettings</strong></summary>

| Group | Field | Default | Description |
| :--- | :--- | :--- | :--- |
| `proxy` | `enabled` | `false` | Route peer/tracker traffic through SOCKS5 |
| `proxy` | `port` | `1080` | SOCKS5 proxy port |
| `proxy` | `strict_leak_guard` | `true` | Block direct TCP, uTP, DHT, and LSD when proxy is enabled |
| `ip_filter` | `enabled` | `false` | Enable IP blocklist filtering (`.p2p`, `.dat`, CIDR) |
| `ip_filter` | `filter_trackers` | `false` | Apply IP blocklist to tracker endpoints |
| `queue` | `enabled` | `false` | Enable active download/seed queue limits |
| `queue` | `max_active_downloads` | `3` | Maximum concurrent downloading torrents |
| `queue` | `max_active_seeds` | `3` | Maximum concurrent seeding torrents |
| `queue` | `max_active_total` | `5` | Maximum combined active torrents |
| `alt_speed` | `download_limit_bps` | `262144` (256 KiB/s) | Alt-Speed download limit |
| `alt_speed` | `upload_limit_bps` | `65536` (64 KiB/s) | Alt-Speed upload limit |
| `alt_speed` | `schedule_enabled` | `false` | Enable scheduled Alt-Speed window |
| `alt_speed` | `start_minute` / `end_minute` | `480` (`08:00`) / `1380` (`23:00`) | Daily schedule window in minutes from midnight |
| `alt_speed` | `days` | `EveryDay` | Active days (`EveryDay`, `Weekdays`, `Weekends`) |
| `storage_staging` | `use_incomplete_dir` | `false` | Stage active downloads in `incomplete_dir` before moving |
| `storage_staging` | `append_incomplete_ext` | `false` | Append `.!hb` suffix to incomplete files |
| `completion` | `notify_on_complete` | `true` | Show Windows tray balloon on download completion |
| `completion` | `run_external_command` | `false` | Execute `command_template` on completion |

</details>
