# Testing

Tests use real artifacts wherever possible: the compiled engine, updater,
bridge, built plugin DLL, NSIS installers and a copied OBS Studio. Nothing is
claimed as passing unless it was run and observed; current results and gaps are
summarised in `docs/IMPLEMENTATION_STATUS.md`.

## 1. Quick commands

```powershell
# Rust unit tests (event normalization, stats, connection, config, DB, IPC, updater, signatures)
cd engine
cargo test --workspace --locked

# Connector bridge unit tests (mocked connector library, real bridge process for some cases)
cd ..\engine\connector-bridge
npm test

# Qt tests (protocol parsing, docks offscreen) - build-all runs CTest with Qt on PATH
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"

# Integration tests (need release binaries: cargo build --release --locked)
node tests\integration\engine-e2e.mjs
node tests\integration\engine-reconnect-e2e.mjs
node tests\integration\updater-e2e.mjs

# Installer / bundled runtime / quick-uninstall test (needs package + test installer)
.\scripts\package.ps1
.\scripts\build-installer.ps1 -TestOnly
.\tests\integration\installer-e2e.ps1
```

## 2. Rust tests (`engine/crates/*`)

Observed local result: `cargo test --workspace --locked` passed **69 tests**
(tld-engine 55, tld-update-core 7, tld-updater 7; 0 failed, 0 ignored).

| Area | What is covered |
| --- | --- |
| `event.rs` | Normalization for chat, gift (including streak updates vs `repeatEnd`), likes, joins, follows, shares, Fan Club, viewer stats; malformed payload handling; sanitization/truncation; ID stability |
| `stats.rs` | Counters, coins/USD estimate, peak viewers, new followers, top gifters, milestone threshold, real vs simulated separation |
| `config.rs` | Defaults, clamping/validation, invalid username/mode/sound/url/log level, atomic save/load, broken config quarantine, secrets separation and redaction |
| `db.rs` | Schema migration, session/event round-trip, batched inserts, retention pruning by count and age, in-memory fallback, SQLite error paths |
| `connection.rs` / `connector.rs` | Connection state transitions, error classification, exponential backoff with jitter and cap, generation suppression, simulator event cycle and event families |
| `protocol.rs` / `ipc.rs` | Frame parsing/serialization, size limits, malformed frames, handshake/auth, version fields, snapshot contracts |
| `engine.rs` | Command handling (`connect`, `disconnect`, `set_config`, retention, clear history), session lifecycle, dedupe, update state transitions, shutdown |
| `tld-update-core` | Manifest validation, canonical payload, signature verification, tamper rejection, version comparison, platform/channel/min-OBS rules, URL checks |
| `tld-updater` | Zip path normalisation/zip-slip rejection, extraction allow-list and required components, byte/size limits, journal/backup/rollback and recovery, status file transitions, version-only flag |

Run `cargo test --workspace --locked` for the authoritative count; the final
status document records the executed result.

## 3. Connector bridge tests (`engine/connector-bridge`)

`npm test` runs 15 tests with Node's built-in test runner: flattening chat,
gift streak vs streak-end, likes, member (never invents a viewer count), room
user stats, follow/share/Fan Club, room info; error classification (offline,
invalid, rate limited, auth); and real child-process bridge tests for stdout
framing, error frames, stream end as status, unexpected socket close as
retryable network error, malformed stdin lines, stdin-close exit and missing
connector module exit code 2.

These tests mock the connector library's network layer where needed. They do
not contact TikTok and do not prove TikTok compatibility; that requires a real
LIVE session (see status document).

## 4. Qt tests (`obs-plugin/tests`)

- `tst_protocol`: JSON IPC parsing/serialization, config/snapshot/event/
  connection/update parsing, missing/unknown fields, malformed input, token/
  handshake handling helpers, sound cue validation and formatting helpers.
- `tst_docks`: creates Statistics, Activity, Alerts, Session and Settings docks
  offscreen with a stub `AppState`/engine transport, feeds snapshots and event
  bursts, checks update banners/alerts/settings dirty-state/validation and
  teardown without crashes or leaks.

CTest sets `QT_QPA_PLATFORM=offscreen`-friendly execution through the test
environment and prepends the Qt `bin` folder to `PATH` so the tests run on a
clean machine without global Qt environment variables. Observed local run:
`tst_protocol` passed (0.09 s) and `tst_docks` passed (0.49 s), 2/2 (100 %).

## 5. End-to-end integration tests (`tests/integration`)

| Test | What it really exercises |
| --- | --- |
| `engine-e2e.mjs` | Starts the release `tld-engine.exe`; verifies welcome/protocol, ping/pong, malformed frame error without disconnect, wrong-token rejection (`auth_failed`, no snapshot), invalid config rejection, simulator connect and all event families, stats totals/USD/top gifters, `source: simulated`, snapshot boundedness, session persistence, clear history, clean shutdown |
| `engine-reconnect-e2e.mjs` | Starts the release engine in live mode with a deterministic fake bridge executable script (`TLD_BRIDGE_DIR` override) that fails with classified errors then succeeds; verifies reconnect backoff/generation, connection state frames, retry cap/stop cancellation and bridge process cleanup. The fake bridge is test-only; it does not contact TikTok |
| `updater-e2e.mjs` | Builds a test-signed manifest and local HTTP server, runs the real `tld-updater.exe` against a temp OBS copy and payload: verifies signature failure rejection, successful download+verify+install with backup of old files, journal recovery/rollback via `--recover-only`, and `--apply-elevated` transaction path; checks status file transitions |
| `installer-e2e.ps1` | Silent install/uninstall of the non-admin NSIS test build into a temp fake OBS folder (verifies DLL, engine, updater, Node runtime, bridge modules, sounds, licenses, install info, uninstaller); then tests `install-plugin.ps1`/`uninstall-plugin.ps1` with the portable layout, bundled `node.exe` loading `tiktok-live-connector`, engine/updater `--version`, and `-RemoveUserData` against a temp LOCALAPPDATA |

All tests create temp folders under `%TEMP%` and clean them up; none modifies
the legacy project, the real OBS installation or `%ProgramData%`.

### What is not covered by automated tests

- A real TikTok LIVE session with live comments/gifts/likes/follows/shares/Fan
  Club events (no broadcaster was available in the build environment). The
  connector path was only exercised far enough to receive TikTok's classified
  `user_offline` response for an offline account.
- A real GitHub-hosted signed release round trip and UAC-elevated install into
  `C:\Program Files\obs-studio` (needs owner signing key and admin approval).
- Uninstall from the real production install location (validated via the NSIS
  test build and a copied OBS folder instead).
- Linux/macOS (not supported).

## 6. Event simulator

The engine's built-in simulator is the event source for tests and manual QA:

- Select **Simulator (test events)** in the Session dock, enter any valid
  username, click **Start monitoring**. Every event row is marked `SIM`, and
  `simulatedEvents` is counted separately from `realEvents`.
- `tests/simulator/simulate-events.mjs` launches the engine with the simulator,
  connects over IPC and prints incoming events; see its README for options.
- `TLD_SIM_INTERVAL_MS` sets the simulator tick (1–5000 ms, default 180 ms).
  The deterministic 12-step cycle covers chat, gifts, like updates, joins,
  follows, shares, Fan Club and room-user updates.
- Failure cases: `engine-reconnect-e2e.mjs` injects offline/rate-limit/network
  failures through a fake bridge; scripted bursts are covered by the simulator
  and Activity/Alerts unit tests.

## 7. Performance tests

See `docs/PERFORMANCE_REPORT.md` and `tests/performance/`:

- `engine-bench.mjs idle|active [seconds] [out.json]` — real engine process
  startup, CPU, working set/private/peak, I/O, event rate and event-to-IPC
  latency (non-blocking process sampling).
- `legacy-bench.ps1` — copies legacy to temp, runs its Node server with the
  bundled Node 22 runtime, measures startup/RAM/CPU/I/O/shutdown.
- `bridge-bench.mjs` — starts the release engine in live mode with the real
  Node bridge (Node 22.24.0 + pinned connector) for a nonexistent user, samples
  the bridge while it connects and exits, and confirms the engine reaps it
  after the permanent `user_not_found`/auth error.
- `obs-bench.ps1` — runs a portable OBS copy without and with the current
  plugin (alternating order, repeated, both windows verified minimized),
  verifies docks registered and engine IPC connected from logs, and computes
  averaged incremental memory and CPU.
- `simulate-events.mjs` (`tests/simulator/`) — standalone simulator CLI that
  prints labelled `[SIMULATED]` events from the real engine.

Current raw results are in `tests/performance/results/`: `engine-idle.json`,
`engine-active.json`, `legacy-idle.json`, `obs.json`, `bridge-offline.json`.

## 8. CI

`.github/workflows/ci.yml` runs on Windows: bridge production `npm ci` +
`npm audit`, `build-all.ps1` (version check, `cargo fmt --check`, Rust release
build + tests, bridge tests, Qt/CTest), the three Node integration tests,
packaging, NSIS installer builds, and `installer-e2e.ps1`. Artifacts (setup
exe, portable zip, update zip, checksums) are uploaded.
`.github/workflows/release.yml` repeats the build on version tags (it rejects a
tag that does not match `VERSION`) and publishes signed manifests when the
signing key secret is configured. These workflows are prepared but have not
run on GitHub from this offline build environment; they are written to mirror
the commands that passed locally.
