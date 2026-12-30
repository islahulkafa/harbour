# AGENTS.md

## Tech Stack & Environment
- Language: C++23 (`CMAKE_CXX_STANDARD 23`) + Rust 2024 (`rust/` workspace), Clang/LLVM on Windows 10/11 (x64)
- Build System: CMake 3.25+ with Ninja (`build/`, `build-release/`, `build-asan/`) invoking Cargo via `cmake/Rust.cmake`
- Compiler Flags: `-Wall -Wextra -Wpedantic -Werror` (`/W4 /WX /utf-8` on MSVC); `cargo clippy -- -D warnings`
- UI & Layout: Win32, Direct3D 12, Skia (`SK_GANESH`, `SK_DIRECT3D`), Yoga Flexbox
- Testing & Tooling: GoogleTest + CTest (`unit_tests`, `integration_tests`), `cargo test`, `.clang-format`, `.clang-tidy`, `rustfmt`
- Extended Docs: [Getting Started](docs/getting-started.md), [Architecture](docs/architecture.md), [Configuration](docs/configuration.md), [CLI Reference](docs/cli-reference.md)

| Path | Responsibility |
| :--- | :--- |
| `rust/crates/harbour_core_rs/` | Pure safe Rust (`#![forbid(unsafe_code)]`): bencode, compression and crypto primitives; torrent metadata, magnets and fast-resume codecs; peer, extension, uTP, KRPC, tracker, HTTP, proxy and LAN codecs; URL, IP filter, RSS and Torznab parsers; peer client IDs, GitHub release metadata and notes, and single-instance IPC framing |
| `rust/crates/harbour_ffi/`, `rust/include/harbour_ffi.h` | Panic-safe `extern "C"` staticlib (`harbour_rs`) linked into `harbour_core` |
| `src/bencode/`, `src/crypto/`, `src/core/inflate.*` | Drop-in C++23 wrappers delegating to `harbour_rs` via `src/core/rust_ffi.hpp` |
| `src/torrent/`, `src/storage/` | C++ metadata/magnet/resume interfaces, native path handling, torrent creation, piece mapping, pad skipping, `DiskManager` |
| `src/net/`, `src/peer/`, `src/dht/`, `src/tracker/` | Socket and DNS I/O, uTP/TCP and proxy transports, peer and DHT state, HTTP/UDP tracker orchestration, Rust codec adapters |
| `src/swarm/`, `src/session/` | Piece picker, choker, rate limiter, `Session`, `SessionSettings`, RSS and Torznab |
| `src/ui/` (`layout/`, `platform/`, `widgets/`, `dialogs/`), `src/cli/` | Win32 + D3D12 + Skia + Yoga desktop UI (`harbour`), local CLI (`harbour_cli`) |
| `tests/unit/`, `tests/integration/`, `tests/fuzz/` | C++ unit and integration tests plus offline libFuzzer harnesses and seed corpora |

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
  - Keep `#![forbid(unsafe_code)]` in `rust/crates/harbour_core_rs`; isolate all `unsafe` FFI and `catch_unwind` guards inside `rust/crates/harbour_ffi`.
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
