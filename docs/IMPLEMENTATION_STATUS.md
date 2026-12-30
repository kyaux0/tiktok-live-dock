# Implementation status

Last updated: 2026-12-20 (v4.0.0 release candidate, commit-less working tree in
`tiktok-live-dock-v4.0/`). The legacy project was inspected read-only and was
not modified. This directory is self-contained and prepared to become the root
of the official repository.

## Release readiness

**Status: release candidate — NOT yet production-ready.** The build, unit
tests, integration tests, installer test build, quick-uninstall flow and OBS
portable load test pass on this machine. Four owner/release gates remain
unverified and are listed in "Remaining work". Do not announce production
readiness until they are closed.

## Phase summary

| Phase | Scope | Status |
| --- | --- | --- |
| 1 | Legacy audit (`docs/ORIGINAL_PROJECT_AUDIT.md`) | Complete |
| 2 | Research, architecture, technology decisions (`docs/ARCHITECTURE.md`, `TECHNOLOGY_DECISIONS.md`) | Complete |
| 3 | Project foundation: Rust engine, IPC, config, logging, C++/Qt plugin, build scripts | Complete |
| 4 | TikTok connectivity: pinned Node bridge adapter, normalization, reconnect, simulator | Implemented and tested with bridge mocks + real TikTok `user_not_found`/offline classification; full LIVE stream **unverified** |
| 5 | Native OBS docks: Statistics, Activity, Alerts, Settings, Session | Complete; loads in OBS 32.2.2 (five docks, IPC connects); dock visibility/position persistence across OBS restarts verified in portable OBS; visual polish not reviewed by a human in this run |
| 6 | Persistence: config validation/quarantine, SQLite history, retention, session records | Complete |
| 7 | Automatic updates: signed manifest core, updater, journal/backup/rollback, LIVE protection, UI | Implemented; signed install/rollback/recovery verified with test key + local server; official key/channel **not configured** |
| 8 | Performance and stability benchmarks (`docs/PERFORMANCE_REPORT.md`) | Measured; 2-hour soak and real-LIVE throughput **not verified** |
| 9 | Installer, portable/update packaging, documentation, quick uninstall | Complete; NSIS test build + quick scripts pass E2E; production installer compiled clean but not installed into real OBS here |
| 10 | Final validation and repository audit | Complete for what this environment can execute; owner gates listed below |

## Implemented functionality

### Engine (`engine/`, Rust workspace)

- `tld-engine.exe`: Tokio actor owning connection state, typed normalized
  events, stats/coins/USD estimate/top gifters, bounded recent events + dedupe,
  session lifecycle, reconnect supervisor (error classes, backoff + jitter,
  generation cancellation), live bridge adapter and built-in simulator
  (`source: "simulated"`), SQLite persistence, config/secrets, update client.
- IPC over a Windows named pipe with a per-launch random token (`engine.token`),
  protocol version 1, 1 MiB frame cap, handshake/auth (`auth_failed`), snapshot
  + additive frames, resync and graceful shutdown. No TCP listener, no HTTP.
- SQLite (`tld.db`, WAL) with `user_version` migration, batched writer,
  sessions/events, bounded retention and clear-history commands; fallback
  behavior when the DB is unavailable is unit-tested.
- `config.json` validated/clamped, atomic writes, broken config moved to
  `config.broken.json` with defaults; optional Euler Stream API key stored in
  separate `secrets.json` and redacted from logs/snapshots.
- `tld-updater.exe`: signed manifest verification (Ed25519 embedded key),
  SHA-256 + size checks, allow-listed zip extraction with zip-slip defence,
  staging, backup, journaled transaction, rollback and recovery, status file,
  OBS-running check, LIVE-session deferral, elevated apply helper with
  unelevated OBS relaunch; `--version` supported for diagnostics.
- `tld-release-tool.exe`: key generation, file hash, package hash, manifest
  signing and verification.
- `tld-update-core`: manifest format, canonical payload, signature and
  version/channel/platform/min-OBS rules.

### Connector bridge (`engine/connector-bridge/`)

- Isolated Node.js process speaking newline-delimited JSON on stdin/stdout.
- Pinned `tiktok-live-connector@2.6.0` (exact version + lockfile), Node.js
  22.24.0 bundled by the installer/package script with official SHA-256 check.
- Covers chat, gifts (streak intermediate vs `repeatEnd`), likes, joins,
  follows, shares, Fan Club, room user/viewer stats, stream end, classified
  errors; extended gift metadata intentionally disabled.
- Optional API key passed via environment variable, not command line.
- 15 bridge tests with mocked connector plus real child-process framing tests.

### OBS plugin (`obs-plugin/`, C++/Qt 6)

- Native plugin using OBS module/frontend APIs; registers five docks
  (Statistics, Activity, Alerts, Session, Settings) during module post-load,
  before OBS restores the saved dock layout (`DockState` in `user.ini`), so
  visible docks and positions persist across OBS restarts; first-run reveal
  and a `Dock layout after OBS restore` log line run at
  `OBS_FRONTEND_EVENT_FINISHED_LOADING`.
- Dark compact theme, status pills, update banner, `SIM` markers, top gifters,
  activity filters, alerts with auto-hide, sound alerts (built-in WAVs, custom
  PCM WAV, preview/test), settings validation/save/revert, diagnostics,
  session history table and clear controls.
- Event-driven UI updates (`AppState` signals); hidden/inactive docks do not
  run timers; no polling loop when idle.
- Engine client with connect timeout/retry/backoff, handshake, auth token,
  frame parser with limits, crash/restart handling.
- Two Qt test executables (`tst_protocol`, `tst_docks`), run via CTest with
  Qt on `PATH` and offscreen platform.

### Installer, packaging and tooling

- `scripts/install-plugin.ps1` (production ProgramData or portable OBS copy),
  `scripts/uninstall-plugin.ps1` + `.cmd` (fast test uninstall, refuses while
  OBS runs, auto-detects layout, optional `-RemoveUserData`, stops matching
  engine process, removes DLL/backend/registry entry).
- NSIS installer (`installer/tiktok-live-dock.nsi`): production build and
  non-admin `/DTLD_TEST_INSTALL` build; detects OBS (64-bit uninstall key,
  WOW6432Node fallback, then `Program Files\obs-studio`), refuses while OBS is
  running, installs DLL + ProgramData backend + bundled Node + bridge modules +
  licenses, writes uninstaller/registry, keeps user data unless chosen.
  Production `$INSTDIR` now uses `SetShellVarContext all` + `$APPDATA`
  (`C:\ProgramData`) because NSIS has no `$PROGRAMDATA` constant.
- `scripts/package.ps1` produces payload, portable zip, slim update zip (DLL,
  engine, bridge code, sounds, licenses; no Node runtime/node_modules/updater)
  and `SHA256SUMS.txt`; collects npm license/notice files into
  `licenses/npm/<package>/`.
- Build scripts: `build-all.ps1` (version check, rustfmt check, Rust release +
  tests, bridge npm ci/test, CMake plugin build + CTest), `setup-obs-sdk.ps1`,
  `gen-obs-import-libs.ps1`, `fetch-node-runtime.ps1`, `gen_assets.py`,
  `make_zip.py`.
- `.github/workflows/{ci,release,upstream-watch}.yml`, issue templates and PR
  template.

### Documentation

README, LICENSE (ISC), THIRD_PARTY_NOTICES, CONTRIBUTING, SECURITY, CHANGELOG,
release notes, and docs: ORIGINAL_PROJECT_AUDIT, ARCHITECTURE,
TECHNOLOGY_DECISIONS, BUILDING, INSTALLATION, CONFIGURATION, TROUBLESHOOTING,
TESTING, PERFORMANCE_REPORT, RELEASING, UPSTREAM_COMPATIBILITY, LICENSING,
IMPLEMENTATION_STATUS (this file).

## Verified in this environment (observed results)

Environment: Windows 11 x64 build 10.0.26300, 16 logical CPUs, 19.84 GB RAM;
Rust stable, Node 24.19.0 tooling + bundled Node 22.24.0, Qt 6.8.3 MSVC 2022
x64, OBS 32.2.2 headers/libs + portable OBS 32.2.2 copy (runtime Qt 6.11.1).

### Builds

- `python scripts/check_versions.py` → `Version check OK: 4.0.0 (10 locations)`.
- `cargo fmt --all -- --check` → exit 0.
- `scripts/build-all.ps1` (Qt/OBS temp paths) → exit 0:
  Rust release build; `cargo test --workspace --locked` **69 passed, 0 failed**
  (tld-engine 55, tld-update-core 7, tld-updater 7); bridge `npm ci` +
  `npm test` **15 passed, 0 failed**; CMake Release build of plugin + tests;
  CTest **2/2 passed** (tst_protocol 0.09 s, tst_docks 0.49 s).
  The rustfmt step was added to `build-all.ps1` after the full run; the
  edited script was then re-run with `-SkipPlugin` (Rust fmt/release/tests,
  bridge npm ci/test) and exited 0.
- `scripts/package.ps1` → exit 0. Node checksum verified
  (`4263b6f7…e635e3366`, v22.24.0); the production `npm ci --omit=dev`
  audit reported 0 vulnerabilities; collected 57 npm license files from 59
  packages (3 packages
  ship no license file, documented); payload 113 MB, portable zip 43,465,080
  bytes, update zip 3,254,027 bytes.
- `scripts/build-installer.ps1` (production + test) → exit 0, no NSIS warnings
  after the `$INSTDIR` fix. Artifacts:
  `dist/tiktok-live-dock-4.0.0-win64-setup.exe` (26 MB) and
  `dist/test/tiktok-live-dock-4.0.0-test-setup.exe` (26 MB). After validation,
  build intermediates (`engine/target`, `node_modules`, `dist/payload`,
  `dist/test`, plugin build dir) were removed. The working tree keeps only the
  final release assets in the git-ignored `dist/`: setup.exe, portable zip,
  update zip and `SHA256SUMS.txt`. A fresh build regenerates the rest.

### Tests

| Test | Result | Notes |
| --- | --- | --- |
| Rust workspace (`cargo test --workspace --locked`) | PASS 69/69 | After final `cargo fmt` |
| Connector bridge (`npm test`) | PASS 15/15 | Mocked connector + child-process bridge tests |
| Qt (`ctest -C Release`) | PASS 2/2 | Offscreen docks/protocol tests |
| `tests/integration/engine-e2e.mjs` | PASS | release engine: handshake, auth rejection, malformed frames, simulator events, stats, sessions, shutdown |
| `tests/integration/engine-reconnect-e2e.mjs` | PASS | fake bridge retryable failures → backoff → new bridge → connected → real event |
| `tests/integration/updater-e2e.mjs` | PASS | test-signed manifest + localhost server, tamper rejection, install/backup, journaled rollback/recovery, elevated transaction path |
| `tests/integration/installer-e2e.ps1` | PASS | NSIS test build silent install/uninstall; portable script install/uninstall; bundled Node loads `tiktok-live-connector`; engine/updater `--version`; `-RemoveUserData` |
| `tests/simulator/simulate-events.mjs` | PASS | prints `[SIMULATED]` events, `realEvents: 0` |
| `tests/performance/engine-bench.mjs idle/active` | PASS | see `docs/PERFORMANCE_REPORT.md` |
| `tests/performance/legacy-bench.ps1` | PASS | legacy idle baseline only |
| `tests/performance/obs-bench.ps1` | PASS | OBS 32.2.2 portable: 5 docks, IPC connected, 2 cycles, minimized verified; combined incremental 33.96 MB private / 44.55 MB WS |
| `tests/performance/bridge-bench.mjs` | PASS | real bridge for nonexistent user: auth/`user_not_found`, bridge sampled while connecting then reaped; combined connect peak 84.28 MB WS / 89.90 MB private |

### OBS portable load test (from `obs.json`)

- Plugin DLL loaded in OBS 32.2.2; log shows `Registered 5 docks` and first-run
  Statistics reveal; engine log shows `IPC client connected client_id=1
  client=obs-plugin version=4.0.0`.
- One transient `Timed out connecting to the engine` at startup, then connect
  ~0.2 s later (retry works as designed).
- Graceful `CloseMainWindow` shutdown; engine exits in 21–131 ms after OBS.
- Dock layout persistence (portable OBS 32.2.2, rebuilt plugin): with a fresh
  OBS config the first run logged `First run: revealed the Statistics dock` and
  `Dock layout after OBS restore: Statistics=shown, Activity=hidden, ...`;
  after a graceful OBS exit (DockState saved) and restart with the same config
  and data dir, the plugin logged `Statistics=shown` with no first-run reveal,
  proving OBS restored the saved layout for the plugin docks.
- Idle incremental RAM: engine 5.34 MB private / 11.94 MB working set; OBS-side
  +28.61 MB private / +32.61 MB working set; combined 33.96 MB private /
  44.55 MB working set (under the 50 MB goal).
- CPU caveat: engine idle ~0.1–0.2 % of one core; OBS process idle CPU measured
  17.3 % (baseline) vs 24.2 % (with plugin) of one core while minimized in
  15 s samples. The +6.9 pp difference was consistent but not profiled; see
  report. Treat OBS-side idle CPU as unoptimized/unproven, not zero.

## Simulated, estimated, or test-only

- Simulator events (`connectorMode: simulator`) are synthetic and always marked
  `source:"simulated"`, shown as `SIM`; never presented as real TikTok data.
- Like milestones and the USD payout are derived/estimated and labelled.
- `engine-reconnect-e2e.mjs` uses a test-only fake bridge script; the updater
  E2E uses a test Ed25519 key and localhost HTTP server; NSIS test build uses
  temp install paths and skips registry writes.
- Demo/test account names in docs and benchmarks (`sim_creator`,
  `tld_bench_offline_9f3k`) are not real users.

## Known issues and limitations

1. **Real TikTok LIVE event stream not verified.** The real bridge reached
   TikTok and classified `user_not_found` (and earlier `user_offline` for an
   offline account), but no active LIVE was available to verify chat, gifts
   (streak end), likes, follows, joins, shares, Fan Club, room stats, stream
   end and reconnect under a real session. This is the main release blocker.
2. **Official update channel not published.** The private key matching the
   embedded public key is not in the repository. Update checks fail cleanly
   until `TLD_RELEASE_SIGNING_KEY` is set and a signed manifest is published.
3. **Production installer not installed into a real OBS/VM here.** The test
   build path and portable flow passed. The production `Program Files` /
   `ProgramData` path, OBS registry auto-detection, UAC elevated apply path and
   Windows Settings > Apps uninstall were not executed on a physical/VM OBS
   install. (A defect in the first production installer build — NSIS has no
   `$PROGRAMDATA` constant — was found from the compiler warning and fixed
   before the final build; the final compile has no such warning.)
4. **GitHub Actions not executed.** CI/release/upstream-watch workflows are
   written and locally YAML/command checked, but have not run on GitHub.
5. **OBS-side idle CPU delta not isolated** (+6.9 pp of one core in minimized
   15 s runs; engine itself ~0.19 %). No idle timer is active in plugin code,
   so per-thread profiling inside OBS is the next step if this is real.
6. **No 2-hour soak / real-LIVE throughput / GPU measurement.** Engine memory
   is bounded and short-run growth is +0.43 MB, but a multi-hour session was
   not run.
7. **Licensing decisions need the owner.** `tiktok-live-connector` is
   AGPL-3.0-only in a separate Node process; confirm this distribution model
   (or adopt AGPL for the combined work). Three npm packages ship no license
   file; crate license texts are not bundled into the payload yet; no
   Authenticode signing of installers/binaries.
8. **Legacy benchmark is partial.** Only legacy Node server idle was measured,
   not legacy CEF browser docks or active LIVE processing.
9. **Platforms.** Windows x64 only; Linux/macOS not implemented or tested.
10. **Extended gift metadata** is disabled (same as legacy); some gift names
    depend on the connector's standard payload.

## Remaining work (owner / release gates)

1. Run a real TikTok LIVE smoke test on a test account/stream and record event
   coverage, reconnect after network interruption, sounds/alerts, and session
   history (checklist in `docs/UPSTREAM_COMPATIBILITY.md`).
2. Configure `TLD_RELEASE_SIGNING_KEY` (or rotate the embedded public key as
   described in `docs/RELEASING.md`), tag `v4.0.0`, let the release workflow
   publish signed manifests and assets, and verify an actual update from the
   published channel.
3. On a clean Windows VM: install production `setup.exe` into real OBS
   (Program Files/ProgramData), verify the five docks and live mode, test
   upgrade and uninstall via Settings > Apps, and confirm the UAC helper path.
4. Push the repository to GitHub and validate CI, release and upstream-watch
   workflow runs (first run may need path tweaks for Chocolatey OBS layout).
5. Confirm licensing (AGPL sidecar, npm notices, crate license bundle) and
   decide on Authenticode signing.
6. Recommended: profile OBS-side idle CPU per thread, run a 2-hour soak with
   simulated or real events, and add optional `cargo deny`/`npm audit`
   scheduled checks.

## Next implementation steps if continuing development

- Add per-thread CPU profiling of OBS + plugin to confirm/eliminate the ~7 pp
  idle delta (e.g. lazy-create hidden docks; avoid rebuilding gifter labels when
  unchanged).
- Add a real-LIVE smoke-test checklist script/log capture and record its
  results in `docs/UPSTREAM_COMPATIBILITY.md`.
- Add Authenticode signing hooks and a crate-license bundle step to
  `package.ps1`/release workflow.
- Consider a Linux/macOS abstraction pass only after Windows live mode is
  verified in production.
