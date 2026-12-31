# Configuration and persistence

Harbour persists session settings, fast-resume files, and UI layout state under the application state directory without external config dependencies.

## Torznab search

Open **Tools > Search Torznab** (`Ctrl+K`). Add a named Prowlarr or Jackett Torznab endpoint without query parameters. Enter the key separately and click **Test** to load categories. Search categories filter results; download categories organize transfers. Select **Add paused** before downloading to review a transfer first.

Use **Filter** to match titles, indexers or categories without another network request. Sort by seeders, size, title or indexer. Double-clicking a result uses the same category and paused setting as **Download**. **Copy Magnet** uses only the hash and title, not private download links.

Select an indexer to edit it, disable it or enable it again. A blank key keeps the stored key, including when you change the URL. Use **New** for a different provider.

Harbour encrypts Torznab indexer API keys (`api_key_dpapi` in `search_indexers.bencode`) and proxy passwords (`proxy_pass_dpapi` in `settings.dat`) using Windows DPAPI scoped to the current user account, migrating legacy plaintext configs on the next save. If a profile is moved to another PC or Windows user where DPAPI decryption fails, Harbour clears only the unreadable secret, logs a warning, and keeps the rest of the configuration intact.

## Windows desktop

Run `harbour.exe --portable`, place an empty `portable.flag` beside the executable, or extract `harbour-<version>-win64-portable.zip`. Harbour uses `state` and defaults to `downloads` beside the executable. Use a writable folder. Each portable folder runs independently of the installed client.

In **Settings > General**, both options are off by default:

- **Start Harbour with Windows** sets the current user's `Harbour` Run entry. Only one copy starts at login. With **Close to system tray** enabled, it launches with `--minimized`.
- **Watch clipboard for magnet links** opens a prefilled Add Torrent dialog for a valid magnet copied from another application. It does not add the transfer without confirmation.

Right-click the table header to enable **Added On**, **Completed On**, **Availability**, **Tags** or **Save Path**, drag any column header to reorder columns (persisted in `ui_state.dat`), double-click a column divider to auto-fit its width, or choose **Reset Columns** to restore default order and widths. The dates use local time. Availability counts full distributed copies plus the fraction of pieces with another copy, including your own pieces. Narrow windows may hide columns until more space is available.

Double-click a torrent row to reveal its destination in Windows Explorer. In the inspector pane, **Peers** (defaulting to Down Speed descending, with a decoded Client column from BEP 10 `v` or Azureus/Shadow/Mainline peer IDs) and **Trackers** (defaulting to BEP 12 tier order) support clickable column sorting, and **Content** includes a live path filter with **All**/**None** priority buttons for matched files plus **Open File** / **Open Containing Folder** (and double-click to open completed files).

The taskbar shows byte-weighted progress in green, yellow when all incomplete downloads are paused, and red on errors. It clears when only seeds remain.

Harbour writes compact crash minidumps (`.dmp`) and redacted session log reports (`.log`) to `<state_dir>\crashes` (retaining the 5 most recent crashes) and opens that folder via **Help > Open Crash Dumps Folder**. Disk space for the download volume appears in the status bar and in **Add Torrent**, and storage write/flush errors pause transfers cleanly in an `Error` state.

Magnet links support BEP 53 `so=` file-index selection (`so=0,2-4`) in **Add Torrent**, background metadata arrival, and **Copy Magnet Link** when files are skipped.

Open **Help > About Harbour** to copy version info, check for GitHub release updates, open the source repository, or click any shipped library to view its license text.

## State directory location

By default on Windows, the desktop client stores runtime state under `%LOCALAPPDATA%\Harbour\state` (falling back to `./state` if `LOCALAPPDATA` is unset).

| Artifact | Purpose | Source |
| :--- | :--- | :--- |
| Session settings | Download path, port, limits, proxy, categories, tags, watch folders | `src/session/settings.hpp` |
| Fast-resume data | Verified piece bitfields, file priorities, v2 piece layers, stats | `src/torrent/resume_data.hpp` |
| DHT routing cache | Persisted DHT node ID and IPv4/IPv6 contacts (`dht_state.bencode`) | `src/dht/dht_node.hpp` |
| Lifetime stats | All-time download, upload, waste, hashfail, and session count (`stats.dat`) | `src/session/session_stats.hpp` |
| RSS feeds & rules | Subscribed RSS/Atom feeds, seen GUIDs, and auto-download rules (`rss.dat`) | `src/session/rss_engine.hpp` |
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
| `prevent_sleep_while_downloading` | `true` | Prevent Windows system sleep while torrents are actively downloading |
| `default_auto_tmm` | `true` | Enable Automatic Torrent Management for newly added torrents |
| `bind_interface` | `""` | Bind all sockets to a specific network interface name (empty = any; engages kill switch if unavailable) |

</details>

## Completion and seeding

In **Settings > Queue**, turn on **Pause when completed** to stop new transfers after files are finalized. Resume a completed torrent to seed it manually. Use **After download** in **Add Torrent** or **Torrent Options > Limits** to inherit this setting or choose a different action for a single torrent.

**When seeding limit is reached** controls what happens at the configured ratio or time limit. By default, Harbour pauses the torrent; **Remove torrent (keep files)** removes it from Harbour without deleting its files. A per-torrent **Seed** choice does not override ratio or time limits.

**Start paused** adds a torrent without starting its transfer. With Automatic Torrent Management off, Add Torrent remembers the last save folder accepted in manual mode. Existing files are still checked before they are used for seeding.

## Proxy, blocklist, and automation defaults

<details>
<summary><strong>View ProxySettings, IpFilterSettings, QueueSettings, and AltSpeedSettings</strong></summary>

| Group | Field | Default | Description |
| :--- | :--- | :--- | :--- |
| `proxy` | `enabled` | `false` | Route peer/tracker traffic through the configured proxy |
| `proxy` | `type` | `Socks5` | Proxy protocol (`Socks5` or `Http` CONNECT; HTTP is TCP-only and skips `udp://` trackers neutrally) |
| `proxy` | `port` | `1080` | Proxy server port |
| `proxy` | `strict_leak_guard` | `true` | Block direct TCP, uTP, DHT, LSD, and UPnP when proxy is enabled (with an HTTP proxy and this disabled, UDP features connect directly) |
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
| `storage_staging` | `preallocate_files` | `false` | Preallocate non-skipped, non-pad files on disk before writing |
| `completion` | `notify_on_complete` | `true` | Show Windows tray balloon on download completion |
| `completion` | `run_external_command` | `false` | Execute `command_template` on completion |

</details>
