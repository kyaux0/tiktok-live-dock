# Changelog

All notable changes are recorded here. Versions follow semantic versioning of
the application (`VERSION`); component versions move together with the app.

## [Unreleased]

- Real TikTok LIVE smoke test on a live broadcaster (release gate).
- Owner signing-key setup (`TLD_RELEASE_SIGNING_KEY`) and first published
  update-channel manifest.
- Optional Authenticode signing of installers/binaries.
- Rust crate license bundle in packaged licenses (see `docs/LICENSING.md`).

## [4.0.0] — 2026-12-20 (release candidate)

First v4 line. Replaces the legacy browser-dashboard + Node server (v3.x)
while keeping the proven `tiktok-live-connector` backend in an isolated sidecar.

### Added

- Native C++/Qt 6 OBS Studio plugin with five docks: **Statistics**,
  **Activity**, **Alerts**, **Session**, **Settings**; registered with
  `obs_frontend_add_dock_by_id` during module post-load (before OBS restores
  its saved dock layout, so visible docks and positions persist across OBS
  restarts), first-run reveal of Statistics, dark compact theme, update
  banner, status pills and `SIM` markers.
- Rust/Tokio engine (`tld-engine.exe`): single-actor state ownership, typed
  normalized events, statistics/coins/USD estimate/top gifters, bounded recent
  events and dedupe, session lifecycle, reconnect supervisor with classified
  errors and exponential backoff + jitter, simulator source, SQLite history.
- Secure local IPC over a Windows named pipe with a per-launch 256-bit token,
  protocol versioning, 1 MiB frame cap, handshake/auth rejection, bounded
  queues and resync/snapshot recovery. No network listener.
- Connector bridge (`engine/connector-bridge`, Node.js) pinned to
  `tiktok-live-connector@2.6.0`: chat, gifts with streak handling, likes,
  joins, follows, shares, Fan Club, room stats, status/error classification;
  optional Euler Stream API key stored separately in `secrets.json`.
- Persistent validated configuration (`config.json`), atomic writes, broken
  config quarantine, optional API key file, SQLite schema with migrations,
  WAL, batched writer, retention limits and clear-history controls.
- Sound alerts played from the OBS process: built-in chime/pop/coin WAVs,
  custom PCM WAV, follow/gift/like-milestone cues, join chime, preview and
  test buttons; disabled by default; streakable gift chime only on streak end.
- Built-in simulator covering every event family with `source: "simulated"`,
  separate real/simulated counters and a CLI runner
  (`tests/simulator/simulate-events.mjs`).
- Automatic update system: Ed25519-signed manifest (embedded public key),
  version/channel/platform/min-OBS checks, SHA-256/size verification,
  allow-listed zip extraction with zip-slip defence, separate updater,
  download progress, install-on-OBS-exit and update-now flows, LIVE-session
  deferral, journal/backup/rollback and interrupted-install recovery;
  Program Files applies through an elevated helper and relaunches OBS
  unelevated.
- Windows x64 NSIS installer (production + non-admin `/DTLD_TEST_INSTALL`
  test build), uninstaller registered in Settings > Apps, bundled Node.js
  22.24.0 LTS (SHA-256 verified) and production bridge modules; portable zip;
  slim update zip; SHA-256SUMS (setup.exe, portable zip, update zip).
- Quick uninstall/dev tooling: `scripts/uninstall-plugin.ps1` (+ `.cmd`),
  `scripts/install-plugin.ps1` (production/portable), auto-detection and
  `-RemoveUserData`.
- Reproducible build/package scripts, version consistency check, generated
  icon and sounds, OBS SDK helper, GitHub Actions CI/release/upstream-watch
  workflows, issue templates, contribution/security/licensing/release docs.
- Tests: Rust unit tests (event normalization, stats, connection/reconnect,
  config, DB, IPC/protocol, engine, update core, updater), 15 bridge tests,
  Qt tests (protocol + docks offscreen via CTest), real-binary integration
  tests (engine simulator, reconnect failure backoff, updater install/rollback/
  recovery, installer + bundled runtime + quick uninstall), performance
  benchmarks and raw result files.

### Changed from legacy v3.x

- Browser docks, Express server, WebSocket ports 3000/3001 and manual Node.js
  setup are removed; state and persistence move into the native engine.
- Gift streak updates are counted only at `repeatEnd` where available; share
  events are now displayed; duplicate provider message IDs are suppressed.
- Alerts, activity filtering, session history, retention, simulator, update
  notifications and diagnostics are new native features.
- `systeminformation` (never surfaced) is dropped.
- Legacy config/sound JSON is not imported; settings start with clean defaults.

### Security

- No localhost listening ports; authenticated named-pipe IPC only.
- No TikTok password/cookie handling; optional API key redacted from logs and
  excluded from snapshots.
- Updates never execute unverified packages; checksum alone is insufficient.
- OBS is never force-closed or updated during an active stream by the product.

### Known limitations / not yet verified

- No full real TikTok LIVE session was available during development; the
  connector path reached TikTok far enough to classify `user_offline`, and
  bridge behavior is covered by mocked unit tests. Complete the LIVE smoke
  test before production announcement.
- Official update manifests are not yet published and the private key for the
  embedded release key is not in the repository; update checks fail cleanly
  until the owner configures signing. Signed install/rollback was verified
  with a test key and local server.
- Production elevated Program Files update path and real OBS uninstall were not
  run against the real OBS install here; the NSIS test build, portable install,
  copied OBS copy and updater transaction tests were used instead.
- `tiktok-live-connector` is AGPL-3.0-only; redistribution requires the
  owner's licensing confirmation (`docs/LICENSING.md`).
- Windows x64 only; Linux/macOS untested.
- Installer binaries are not Authenticode-signed.
