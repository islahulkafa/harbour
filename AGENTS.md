# AGENTS.md

## Tech Stack & Environment
- Language: C++23 (`CMAKE_CXX_STANDARD 23`), Clang/LLVM on Windows 10/11 (x64)
- Build System: CMake 3.25+ with Ninja (`build/`, `build-release/`, `build-asan/`)
- Compiler Flags: `-Wall -Wextra -Wpedantic -Werror` (`/W4 /WX /utf-8` on MSVC)
- UI & Layout: Win32, Direct3D 12, Skia (`SK_GANESH`, `SK_DIRECT3D`), Yoga Flexbox
- Testing & Tooling: GoogleTest + CTest (`unit_tests`, `integration_tests`), `.clang-format`, `.clang-tidy`
- Extended Docs: [Getting Started](docs/getting-started.md), [Architecture](docs/architecture.md), [Configuration](docs/configuration.md), [CLI Reference](docs/cli-reference.md)

| Path | Responsibility |
| :--- | :--- |
| `src/bencode/`, `src/crypto/` | Canonical bencode parser, SHA-1/SHA-256, BEP 52 Merkle trees, RC4/MSE, `Result<T>` |
| `src/torrent/`, `src/storage/` | Metadata/magnet/resume codecs, piece mapping, pad skipping, `DiskManager` |
| `src/net/`, `src/peer/`, `src/dht/`, `src/tracker/` | Sockets, uTP/TCP, peer wire codec, DHT, HTTP/UDP trackers |
| `src/swarm/`, `src/session/`, `src/api/` | Piece picker, choker, rate limiter, `Session`, `SessionSettings`, HTTP/1.1 + JSON REST API & Web UI |
| `src/ui/` (`layout/`, `platform/`, `widgets/`, `dialogs/`), `src/cli/`, `webui/` | Win32 + D3D12 + Skia + Yoga desktop UI (`harbour`), CLI/daemon (`harbour_cli`), Svelte 5 + Tailwind v4 Web UI |
| `tests/unit/`, `tests/integration/` | Unit tests (`157`) and loopback swarm integration tests (`36`) |

## Key Commands
- Bootstrap Skia (one-time): `./scripts/bootstrap-skia.ps1`
- Configure Debug: `cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
- Configure ASan: `cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON`
- Configure Release: `cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release`
- Build Debug: `cmake --build build`
- Build Release: `cmake --build build-release`
- Run All Tests: `ctest --test-dir build --output-on-failure`
- Run Single Unit Test: `./build/tests/unit_tests.exe --gtest_filter=UiDropdownTest.*`
- Run Single Integration Test: `ctest --test-dir build -R BitTorrentV2IntegrationTest --output-on-failure`
- Format File: `clang-format -i src/ui/widgets/widgets.cpp`
- Static Analysis: `clang-tidy -p build src/ui/widgets/widgets.cpp`

## Boundaries
- **Always:**
  - Compile both `build` and `build-release` and pass `ctest --test-dir build --output-on-failure` before reporting completion.
  - Use RAII handles and smart pointers (`std::unique_ptr`, `std::shared_ptr`) for all OS, socket, file, and GPU resources.
  - Keep pure UI layout/state logic (`src/ui/layout/`: `table_model`, `widget_state`, `ui_state`, `theme`, `yoga_node`) decoupled from Skia/Win32 in `harbour_ui_layout` so unit tests run headless.
  - Register new `.cpp` sources in `src/CMakeLists.txt` or `tests/CMakeLists.txt` explicitly.
- **Ask First:**
  - Modifying `cmake/Dependencies.cmake`, `CMakeLists.txt`, or `third_party/` submodules.
  - Changing on-disk serialization schemas in `SessionSettings`, `UiState`, or fast-resume files.
  - Staging or creating git commits (`git add`, `git commit`).
- **Never:**
  - Never suppress compiler warnings or remove `-Werror` / `/WX` from `cmake/CompilerWarnings.cmake`.
  - Never materialize virtual BEP 47/52 pad files on disk in `storage/` or display them in file lists.
  - Never introduce `TODO`, `FIXME`, stub handlers, or mock bypasses in production code under `src/`.
  - Never block the Win32 UI thread on network or disk I/O; communicate via `SessionSnapshot` and `PostWake()`.

## Code & Architecture Patterns

### Error Handling (`Result<T>`)
```cpp
// Good: propagate typed Error with source_location context
harbour::Result<TorrentMeta> ParseTorrentFile(const std::filesystem::path& path);

// Bad: swallow errors or throw raw exceptions across module boundaries
TorrentMeta ParseTorrentFileOrThrow(const std::string& path);
```

### Non-Owning Views & Modern C++23
```cpp
// Good: accept std::span / std::string_view for read-only buffers
[[nodiscard]] std::optional<std::size_t> HitTestColumnDivider(
    float x,
    std::span<const float> col_widths
) noexcept;

// Bad: copy vectors or pass raw pointer + length pairs
int HitTestColumnDivider(const float* widths, int count, float x);
```

## Verification Protocol
- Run full verification after the final edit:
  ```powershell
  cmake --build build; if ($LASTEXITCODE -eq 0) { ctest --test-dir build --output-on-failure }; if ($LASTEXITCODE -eq 0) { cmake --build build-release }
  ```
- When committing (only when requested), commit all active workspace changes in a single commit with a single-line imperative header and no body.
