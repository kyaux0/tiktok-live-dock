# Building from a fresh clone (Windows x64)

The repository is self-contained: it does not reference the legacy project or
files outside the repo. The tools and SDKs below are build-time prerequisites
only; users of the release installer do not need them.

## 1. Prerequisites

| Tool | Version used here | Notes |
| --- | --- | --- |
| Windows | 10/11 x64 | Windows x64 only in v4.0 |
| Visual Studio 2022 Build Tools | MSVC 14.41 (v143), Windows SDK 10.0.26100/22000 | "Desktop development with C++" workload |
| Rust | stable 1.80+ (built with 1.99.1) | `rustup` default toolchain, `x86_64-pc-windows-msvc` |
| Node.js + npm | Node 22+ (built with Node 24 tooling, bundles 22.24.0) | for bridge `npm ci`, tests and scripts |
| CMake | 3.22+ (built with 4.4.4) | Visual Studio 17 2022 generator |
| Python | 3.10+ (built with 3.12) | runs `scripts/check_versions.py`, `make_zip.py`; `aqtinstall` for Qt in CI |
| Qt | 6.8.3 `win64_msvc2022_64` | Must be MSVC 2022 x64 and ABI-compatible with OBS's Qt 6 runtime; tested with 6.8.3 build + OBS 32.2.2 (Qt 6.11 runtime) |
| OBS Studio | 32.2.2 tested | Installed copy; its version is used to download matching headers |
| NSIS | 3.13 recommended | Only for building the installer; `-TestOnly` also needs it |

PowerShell 5.1 (built into Windows) is enough for the scripts; PowerShell 7 is
fine too. No `sudo` is needed for building, tests, or packaging.

## 2. Fresh clone walkthrough

```powershell
git clone <your-fork-or-repo-url> tiktok-live-dock
cd tiktok-live-dock

# 0. Verify version consistency across all manifests/sources
python scripts\check_versions.py

# 1. Install Qt 6.8.3 (if not already present)
python -m pip install aqtinstall
python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O C:\Qt
# Qt root: C:\Qt\6.8.3\msvc2022_64

# 2. Download OBS source headers matching the installed OBS and generate
#    obs.lib / obs-frontend-api.lib from the installed OBS DLLs.
#    Default output: obs-plugin\build\obs-sdk\{src,lib}
.\scripts\setup-obs-sdk.ps1 -ObsRoot "C:\Program Files\obs-studio"

# 3. Build everything and run unit tests (Rust, bridge, Qt/CTest)
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"

# 4. Run the end-to-end tests (uses the release binaries from step 3)
node tests\integration\engine-e2e.mjs
node tests\integration\engine-reconnect-e2e.mjs
node tests\integration\updater-e2e.mjs

# 5. Package release archives; downloads Node 22.24.0 and verifies its SHA-256
.\scripts\package.ps1

# 6. Build production + non-admin test NSIS installers
#    (finds NSIS on PATH, in Program Files, or in LOCALAPPDATA\tauri\NSIS)
.\scripts\build-installer.ps1

# 7. Test install/uninstall, bundled runtime and quick uninstall
.\tests\integration\installer-e2e.ps1
```

What the scripts do:

- `setup-obs-sdk.ps1`: reads `obs64.exe` ProductVersion (or `-SourceRef`),
  downloads the matching `obs-studio` source archive (cached in
  `%TEMP%\tld-obs-sdk-cache`), copies `libobs/` and `frontend/api/` headers to
  `obs-plugin\build\obs-sdk\src`, and generates import libraries from the
  installed `obs.dll` / `obs-frontend-api.dll` using `dumpbin`/`lib` from
  Visual Studio (`scripts/gen-obs-import-libs.ps1`). If the GitHub tag for a
  version is unavailable, pass `-SourceRef <tag>` or `-SourceDir <checkout>`.
- `build-all.ps1`: runs `check_versions.py`, `cargo fmt --all -- --check`,
  `cargo build --release --locked`, `cargo test --workspace --locked`,
  `npm ci` + `npm test` in the bridge,
  configures CMake, builds the plugin Release target and runs CTest. It
  prepends Qt's `bin` to `PATH` for tests through CTest's
  `ENVIRONMENT_MODIFICATION` (no manual Qt PATH setup needed).
- `package.ps1`: installs production bridge dependencies (`npm ci --omit=dev`
  unless `-SkipBridgeInstall`), fetches/extracts Node 22.24.0 with checksum
  verification unless `-NodeRuntimeDir` is supplied, and builds
  `dist\payload`, `dist\tiktok-live-dock-<version>-win64-portable.zip` and
  `dist\tiktok-live-dock-<version>-win64-update.zip`, plus `SHA256SUMS.txt`.
  The update zip contains only the plugin DLL and `plugin-data` (engine, bridge
  code/node_modules, sounds, licenses) — no Node runtime, no updater.
- `build-installer.ps1`: runs `makensis` twice (production and
  `/DTLD_TEST_INSTALL`), writing `dist\tiktok-live-dock-<version>-win64-setup.exe`
  and `dist\test\tiktok-live-dock-<version>-test-setup.exe`. Pass `-SkipTestBuild`
  or `-TestOnly` to build one; pass `-MakeNsis <path>` if NSIS is elsewhere
  (NSIS compression takes several minutes because node.exe is inside).

Build outputs are already ignored by `.gitignore` (`dist/`, `engine/target/`,
`obs-plugin/build/`, `**/node_modules/`, etc.). Never commit them.

### Manual CMake build (without build-all)

```powershell
cmake -S obs-plugin -B obs-plugin\build -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64" `
  "-DOBS_SDK_DIR=$PWD\obs-plugin\build\obs-sdk\src" `
  "-DOBS_LIB_DIR=$PWD\obs-plugin\build\obs-sdk\lib" `
  -DTLD_BUILD_TESTS=ON
cmake --build obs-plugin\build --config Release --parallel
ctest --test-dir obs-plugin\build -C Release --output-on-failure
# DLL: obs-plugin\build\out\obs-plugins\64bit\Release\tiktok-live-dock.dll
```

`OBS_SDK_DIR` and `OBS_LIB_DIR` can also come from environment variables of the
same name. `Qt6 6.5+` (Core, Gui, Widgets, Network, Test) is required.

## 3. Rust and bridge commands

```powershell
cd engine
cargo build --release --locked          # tld-engine.exe, tld-updater.exe, tld-release-tool.exe
cargo test --workspace --locked         # unit tests
cargo fmt --all -- --check              # style check

cd connector-bridge
npm ci                                   # dev dependencies for tests
npm test                                 # 15 bridge tests
npm ci --omit=dev                        # production node_modules (package.ps1 does this)
```

The workspace pins all Rust dependencies in `engine/Cargo.lock`; the bridge
pins `tiktok-live-connector` to an exact version in `package.json` and
`package-lock.json`. `--locked` and `npm ci` are used so a fresh clone builds
the same dependency graph.

## 4. Installing a development build

For a copied/portable OBS folder:

```powershell
.\scripts\install-plugin.ps1 -ObsRoot "C:\path\to\obs-copy" -Portable -NoRunningCheck
```

For the real OBS installation (elevated PowerShell for Program Files and
ProgramData):

```powershell
.\scripts\install-plugin.ps1 -ObsRoot "C:\Program Files\obs-studio"
```

Use `-PayloadDir dist\payload` if packaging output is elsewhere. For fast
removal use `scripts\uninstall-plugin.ps1` (see README).

## 5. Signing and release builds

`scripts\package.ps1` and `build-installer.ps1` produce unsigned artifacts
(the binaries themselves are not Authenticode-signed; update manifests are
Ed25519-signed separately). Unsigned installers will trigger Windows SmartScreen
"unknown publisher" warnings until the owner adds Authenticode signing; that is
a release-owner task, not required for local builds.

Signing manifests requires `tld-release-tool.exe` and a private key file; see
`docs/RELEASING.md`. Never commit or paste the private key.

## 6. CI

`.github/workflows/ci.yml` mirrors the steps above on `windows-latest`:
installs Node 22, Rust, Qt 6.8.3 via `aqtinstall`, OBS Studio + NSIS via
Chocolatey, prepares the OBS SDK with `scripts/setup-obs-sdk.ps1`, runs
`build-all.ps1`, runs the Node integration tests, packages, builds installers,
runs `installer-e2e.ps1`, and uploads artifacts. The workflow definitions have
not executed on GitHub from this build environment; use them as the
reproducible CI recipe and check the first run.

## 7. Common build problems

| Symptom | Cause / fix |
| --- | --- |
| `OBS SDK headers not found` | Run `scripts\setup-obs-sdk.ps1` with the installed OBS path; or pass `-ObsSdkDir`. |
| `OBS import libraries not found` | Same script generates `obs.lib` and `obs-frontend-api.lib`; ensure VS Build Tools `dumpbin`/`lib` are installed. |
| `Could not find Qt6` | Pass the correct `-QtRoot` (msvc2022_64, not mingw) or set `CMAKE_PREFIX_PATH`. |
| CTest passes/fails with missing Qt DLLs | `build-all.ps1` sets `ENVIRONMENT_MODIFICATION` to prepend Qt `bin`; running the `.exe` manually requires Qt `bin` on `PATH` and `QT_QPA_PLATFORM=offscreen`. |
| OBS does not load the DLL | Check the plugin was built x64 Release against OBS headers matching the installed OBS, and that Qt's major/minor matches OBS's bundled Qt (OBS 32.2.2 ships Qt 6.11; Qt 6 is ABI-compatible within the major version for the tested widgets/APIs). Check OBS log `[tiktok-live-dock]` lines. |
| `makensis` not found | Install NSIS 3 (`choco install nsis`) or pass `-MakeNsis "C:\path\makensis.exe"`. |
| Installer build seems slow | NSIS solid LZMA compression of ~115 MB payload (node.exe + modules) takes several minutes; that is expected. |
| `npm ci` lockfile mismatch | Do not edit `package.json` without regenerating `package-lock.json`; the bridge pins `tiktok-live-connector` exactly. |
