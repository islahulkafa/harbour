# Get started with Harbour

Configure dependencies, build Debug and Release binaries on Windows, and run the automated test suite.
Requires Windows 10/11 (x64), Clang/LLVM, CMake 3.25+, Ninja, Rust (`rustc`/`cargo`), and Python 3.

## Clone submodules and bootstrap Skia

Harbour uses Yoga Flexbox, GoogleTest, and Skia from `third_party/`, linking against a local static `skia.lib` under `third_party/skia/out/Debug` and `third_party/skia/out/Release`.

1. Clone the repository with submodules:

```powershell
git clone --recursive https://github.com/islahulkafa/harbour.git
cd harbour
```

2. Sync Skia dependencies and build `skia.lib`:

```powershell
./scripts/bootstrap-skia.ps1
```

> [!NOTE]
> `bootstrap-skia.ps1` only needs to run once after cloning or updating `third_party/skia`. Without `skia.lib`, `harbour_cli` and `unit_tests` can still build, while `harbour.exe` requires Skia (`HARBOUR_HAS_SKIA`).

## Build Debug and run tests

1. Configure and compile the Debug build:

```powershell
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

2. Run the unit and integration test suites via CTest (and optionally Rust checks directly):

```powershell
cargo fmt --manifest-path rust/Cargo.toml --all --check
cargo clippy --manifest-path rust/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path rust/Cargo.toml
ctest --test-dir build --output-on-failure
```

## Build Release or Sanitizer variants

1. Configure and compile the optimized Release build:

```powershell
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

2. Optionally enable AddressSanitizer (`ENABLE_ASAN=ON`), UBSan (`ENABLE_UBSAN=ON`), or TSan (`ENABLE_TSAN=ON`) in a separate build directory:

```powershell
cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

> [!IMPORTANT]
> `ENABLE_ASAN` and `ENABLE_TSAN` are mutually exclusive in `cmake/Sanitizers.cmake`. Always use separate build directories when switching sanitizers.

## Launch the desktop client or CLI

- Desktop GUI: `./build-release/src/harbour.exe`
- CLI: `./build-release/src/harbour_cli.exe` (see [CLI reference](./cli-reference.md))

## Package Windows installer and portable archives

To build Release binaries, run tests, and produce `dist/` release artifacts (standard ZIP, portable ZIP with `portable.flag`, PDB symbols ZIP, Inno Setup 7 installer if installed, `SHA256SUMS.txt`, and extracted changelog release notes):

```powershell
./scripts/package-release.ps1
```
