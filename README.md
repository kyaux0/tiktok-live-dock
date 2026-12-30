# TikTok LIVE Dock v4

A native OBS Studio plugin for TikTok LIVE streams, backed by a small Rust
engine. It replaces the legacy browser-dashboard + Node server design with five
native Qt docks, persistent SQLite history and a signed automatic updater,
while keeping the TikTok connectivity that already worked: a pinned
`tiktok-live-connector` sidecar in an isolated Node.js process.

- **Native, not a browser**: Qt widgets docked inside OBS (no Electron, no
  WebView2, no external dashboard window).
- **Quiet during games**: event-driven engine; the idle engine uses about
  12 MB working set and 0.1 % of one CPU core, and the plugin + engine add
  about 34 MB private RAM (45 MB working set) inside OBS in the measured idle
  run. No Node process runs when idle. See
  [docs/PERFORMANCE_REPORT.md](docs/PERFORMANCE_REPORT.md).
- **Honest data**: real TikTok events, simulator test events (`SIM`) and derived
  values (like milestones, estimated payout) are labelled separately.
- **Windows x64 first**: NSIS installer bundles the Node runtime; Linux/macOS
  are not supported or tested yet.

> Unofficial community project. Not affiliated with, endorsed by, or sponsored
> by TikTok. TikTok's LIVE webcast protocol is unofficial and can change at any
> time; see [docs/UPSTREAM_COMPATIBILITY.md](docs/UPSTREAM_COMPATIBILITY.md).

## What is in the box

| Dock | What it does |
| --- | --- |
| **TikTok LIVE: Statistics** | Connection pill, viewers, likes, followers, gifts, estimated payout, session duration, top gifters, event counters (real vs simulated) and the update banner. |
| **TikTok LIVE: Activity** | Virtualized chronological feed with type filters (chat, gifts, follows, joins, shares, Fan Club, milestones, system) and a `SIM` marker. |
| **TikTok LIVE: Alerts** | Focused overlay-style event cards with configurable visibility per event type and auto-hiding join alerts. |
| **TikTok LIVE: Session** | Username + mode (live / simulator), Start/Stop monitoring, connection details, session history table and stored-data controls. |
| **TikTok LIVE: Settings** | Counting, alert visibility/timing, sound cues with test buttons, optional Euler Stream API key, updates, retention, log level, save/revert. |

Additional behaviour:

- **Rust engine (`tld-engine.exe`)**: owns TikTok connection lifecycle,
  normalization, statistics, SQLite sessions/events, configuration, update
  checks and IPC. It keeps running if docks are hidden.
- **IPC**: Windows named pipe with a per-launch random token, protocol version
  and frame-size limit. No network port is opened by the plugin or engine.
- **Persistence**: `config.json` + separate `secrets.json` (optional API key)
  and a SQLite database with bounded retention.
- **Automatic updates**: signed release manifest (Ed25519), SHA-256 package
  check, separate updater, journaled install with backup/rollback, and LIVE
  stream protection ("Install on OBS exit" is always available; "Update now"
  is deferred while OBS is streaming).
- **Event simulator**: built into the engine (`connectorMode: simulator`) for
  testing all event types, sounds and alerts without a real LIVE session. Every
  simulated event is tagged `source: "simulated"` and shown with `SIM`.
- **Quick uninstall**: NSIS uninstaller, Settings > Apps entry, and
  `scripts/uninstall-plugin.ps1` for fast test cycles (see below).

## Install (Windows x64)

1. Close OBS Studio.
2. Download `tiktok-live-dock-4.0.0-win64-setup.exe` from the releases page
   (once published by the owner) and run it. It detects OBS Studio, installs
   the DLL and backend into OBS and `%ProgramData%\obs-studio\plugins\tiktok-live-dock`,
   bundles Node.js 22.24.0, and registers an uninstaller.
3. Open OBS Studio, choose **View > Docks > TikTok LIVE: Session**, type the
   TikTok username (without `@`), keep **Live connector**, and click
   **Start monitoring**.
4. Open the other TikTok LIVE docks the same way. On first run the Statistics
   dock is revealed automatically; OBS remembers your dock layout afterwards.

**Persistence:** the installer stays in OBS and ProgramData across restarts and
reboots, settings and history stay in `%LOCALAPPDATA%\TikTokLIVEDock`, and OBS
saves the visible TikTok docks and their positions in its `user.ini`
(`DockState`). The plugin adds its docks before OBS restores that layout, so
the same docks come back when you reopen OBS.

No manual Node.js or Rust installation is needed with the installer. A portable
zip (`tiktok-live-dock-4.0.0-win64-portable.zip`) contains the same payload for
inspection or manual use with `scripts/install-plugin.ps1`.

**OBS version**: built and smoke-tested against OBS Studio 32.2.2 (Qt 6.11
runtime) with the OBS 32.2.2 SDK. Minimum supported version is 31.0.0 as
declared in update manifests; only 32.2.2 has been tested here.

## Quick uninstall from OBS Studio

Use any of these:

```powershell
# From the repository root (closes nothing for you; refuses while OBS is running)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1

# Also delete saved settings, session history and logs in %LOCALAPPDATA%\TikTokLIVEDock
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 -RemoveUserData

# Portable test install inside an OBS copy
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 -ObsRoot "C:\path\to\obs-copy"
```

There is also `scripts\uninstall-plugin.cmd` for double-click use. If you
installed with the NSIS installer, `uninstall.exe` is registered in Windows
Settings > Apps and stored in `%ProgramData%\obs-studio\plugins\tiktok-live-dock`.
Portable OBS copies use a `tiktok-live-dock\uninstall.exe` next to the backend.
User data is kept unless you choose to remove it.

## How it works

```text
┌──────────────────────────── OBS Studio (obs64.exe) ───────────────────────────┐
│  Native Qt 6 plugin (tiktok-live-dock.dll)                                    │
│  Statistics · Activity · Alerts · Settings · Session   (AppState / Qt signals) │
└───────────────────────────────┬───────────────────────────────────────────────┘
                                │ Windows named pipe, newline JSON, token + protocol 1
                                ▼
┌──────────────────────── Rust engine (tld-engine.exe, Tokio) ──────────────────┐
│ actor: connection state · normalization · stats · dedupe · sessions · updates  │
│ SQLite writer task (WAL, batched transactions, retention)                      │
│ connector adapter ── live: spawns bridge │ simulator: synthetic sandbox        │
└───────────────────────────────┬───────────────────────────────────────────────┘
                                │ stdin/stdout JSON lines (when live monitoring)
                                ▼
┌──────────── Node.js 22 sidecar (connector-bridge/bridge.mjs) ─────────────────┐
│ tiktok-live-connector 2.6.0 (pinned) → TikTok LIVE webcast WebSocket          │
└───────────────────────────────────────────────────────────────────────────────┘
```

The OBS process only renders widgets and relays commands/sounds. The engine is
the single source of truth and exits when OBS exits. See
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full design, lifecycle and
failure handling, and [docs/TECHNOLOGY_DECISIONS.md](docs/TECHNOLOGY_DECISIONS.md)
for why each technology was chosen.

## Repository layout

```text
engine/                     Rust workspace
  crates/tld-engine/        engine binary + library (IPC, stats, DB, updater driver)
  crates/tld-updater/       separate updater executable (download, verify, transaction, rollback)
  crates/tld-update-core/   manifest format, signature verification, version logic
  crates/tld-release-tool/  maintainer CLI: keygen, hashes, sign/verify manifests
  connector-bridge/         Node sidecar (bridge.mjs) + tests + lockfile
obs-plugin/                 C++/Qt 6 native OBS plugin, docks, IPC client, Qt tests
installer/                  NSIS installer/uninstaller script (production and test modes)
assets/                     Generated icon and alert WAV sounds
scripts/                    Build, packaging, installer, install and quick-uninstall scripts
tests/integration/          Real engine/bridge/updater/installer end-to-end tests
tests/performance/          Reproducible benchmarks and raw result JSON
tests/simulator/            Simulator CLI for manual/automated testing
docs/                       Audit, architecture, guides, reports, status
.github/                    CI, release and upstream-watch workflows, issue templates
```

## Build and test

Prerequisites for building on Windows x64: Visual Studio 2022 Build Tools
(MSVC v143 + Windows SDK), Rust stable (1.80+), CMake 3.22+, Node.js 22+,
Python 3 (scripts and `aqtinstall`), Qt 6.8.3 MSVC 2022 x64, OBS Studio + matching
SDK headers/import libraries, and NSIS 3 for the installer. The CI workflow
installs these automatically.

```powershell
# 1. One-time OBS SDK headers/import libraries (downloads OBS source for the installed tag)
.\scripts\setup-obs-sdk.ps1 -ObsRoot "C:\Program Files\obs-studio"

# 2. Build + unit test everything (Rust, bridge, Qt/CTest)
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"

# 3. End-to-end tests (release binaries required)
node tests\integration\engine-e2e.mjs
node tests\integration\engine-reconnect-e2e.mjs
node tests\integration\updater-e2e.mjs
.\tests\integration\installer-e2e.ps1   # after packaging + test installer build

# 4. Package archives, build installers, test them
.\scripts\package.ps1
.\scripts\build-installer.ps1
```

Detailed instructions, CI notes and a fresh-clone walkthrough are in
[docs/BUILDING.md](docs/BUILDING.md). Tests are described in
[docs/TESTING.md](docs/TESTING.md). Measurements are in
[docs/PERFORMANCE_REPORT.md](docs/PERFORMANCE_REPORT.md).

## Data and configuration locations

| What | Where |
| --- | --- |
| Plugin DLL | `<OBS>\obs-plugins\64bit\tiktok-live-dock.dll` |
| Backend (production) | `%ProgramData%\obs-studio\plugins\tiktok-live-dock\` |
| Backend (portable) | `<OBS>\obs-plugins\64bit\tiktok-live-dock\` |
| Settings, database, logs | `%LOCALAPPDATA%\TikTokLIVEDock\` (`config.json`, `secrets.json`, `tld.db`, `logs\`) |

See [docs/CONFIGURATION.md](docs/CONFIGURATION.md) for every setting and
retention rule, and [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) for
diagnostics.

## Automatic updates: current status

The update system is implemented and tested (signature tamper rejection,
checksum/size checks, staged install, backup, rollback and recovery; see
`tests/integration/updater-e2e.mjs` and the Rust tests). The release public key
is embedded in `tld-update-core` and **its private key is not in this
repository**. No official update manifest has been published yet, so update
checks return "not available / failed" until the owner configures the
`TLD_RELEASE_SIGNING_KEY` GitHub secret and publishes the `update-channel`
release. See [docs/RELEASING.md](docs/RELEASING.md).

## Licensing

Project code is ISC (see `LICENSE`). The bundled connector sidecar uses
`tiktok-live-connector`, which is **AGPL-3.0-only**; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
[docs/LICENSING.md](docs/LICENSING.md) for the obligations and the decision
that the project owner must confirm before redistributing binaries.

## Status, limitations and contributing

- [docs/IMPLEMENTATION_STATUS.md](docs/IMPLEMENTATION_STATUS.md): what is
  implemented, verified, simulated, or still unverified.
- [docs/ORIGINAL_PROJECT_AUDIT.md](docs/ORIGINAL_PROJECT_AUDIT.md): legacy
  audit and migration map.
- [CONTRIBUTING.md](CONTRIBUTING.md) and [SECURITY.md](SECURITY.md).
- [CHANGELOG.md](CHANGELOG.md).

The most important unverified item is a full real TikTok LIVE session with
every event type (see status document); the connector code path is the pinned
upstream library and was tested against TikTok far enough to receive a
classified `user_offline` response, but no live broadcaster was available in
the build environment. Treat v4.0.0 as release-candidate until that check and
the owner's signing-key setup are complete.
