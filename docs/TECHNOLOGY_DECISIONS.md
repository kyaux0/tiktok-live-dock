# Technology decisions

This file records the main architectural choices, the alternatives considered,
and the consequences. The priority order is reliability, low resource use,
smooth OBS integration, then maintainability. Choices were validated by
building and running the product, not only by inspection.

## 1. Native OBS plugin in C++/Qt Widgets (accepted)

**Decision**: write a C++17 OBS module using the supported `obs-module.h` and
`obs-frontend-api.h` APIs. Create five `QWidget` docks and register them with
`obs_frontend_add_dock_by_id`. Link against the Qt 6 DLLs that OBS already
ships.

**Alternatives considered**:
- Browser docks + localhost server (legacy): works everywhere OBS runs, but
  needs CEF renderers, exposed HTTP/WebSocket ports, external Node.js service
  and manual dock URLs. Rejected because it is the main overhead/fragility
  source and does not feel native.
- Electron/Tauri/WebView2 companion window: heavier, extra runtime, separate
  window, more attack surface. Rejected.
- QML: viable, but these docks are simple lists/labels/forms; Qt Widgets with a
  stylesheet use less memory, require no QML runtime and are easier to test
  under `QT_QPA_PLATFORM=offscreen`. Rejected for this UI.
- Dear ImGui or OBS custom draw: not native OBS docks and poor accessibility.

**Trade-offs**: ABI tied to OBS's Qt major/minor and MSVC toolchain; OBS SDK
headers/import libraries must be fetched at build time because OBS Windows
installers ship no SDK. The CMake build validates the Qt/OBS combination and
the plugin was loaded into OBS Studio 32.2.2 (Qt 6.11 runtime) in the portable
test copy. Qt is not bundled, avoiding LGPL packaging work and ABI conflicts.

## 2. Rust engine with Tokio (accepted)

**Decision**: move connectivity supervision, normalization, statistics,
sessions, persistence, update orchestration and IPC into a Rust binary. Use
Tokio (2 worker threads), Serde, tracing, rusqlite (bundled SQLite), reqwest
with rustls, ed25519-dalek and zip.

**Alternatives considered**:
- Keep Node.js as the only backend (legacy): minimal rewrite, but keeps the
  single-event-loop monolith, requires Node for every feature, and offers no
  strong typing or crash isolation from connector code.
- C++ engine inside OBS: would avoid a process, but a connector crash or
  blocking DB work would freeze OBS; Rust's ownership and typed serde model
  are a better fit for the event pipeline.
- Go: good runtime, but adds another toolchain for plugin + updater and less
  convenient Windows named-pipe/NTFS ACL handling in this codebase.

**Axum was evaluated and not used**: the product has no need for an HTTP
interface. A local HTTP API would add a listening socket, CORS/origin concerns
and another protocol layer. IPC is a named pipe only.

**SQLx was evaluated and not used**: the engine's database access is a single
writer task using short transactions. Bundled `rusqlite` avoids async driver
machinery, compiles SQLite in (no external DLL), and makes batching explicit.
A dedicated blocking task keeps SQLite off the Tokio reactor; the actor sends
commands over a bounded channel.

**Trade-offs**: the engine adds ~12 MB working set idle and ~6 MB private
bytes. Rust build times are longer than Node's, handled by CI caching. The
engine binary is self-contained and needs no runtime.

## 3. TikTok connectivity: isolated Node sidecar (accepted)

**Decision**: keep `tiktok-live-connector` pinned to **2.6.0**, run it in a
small Node.js 22.24.0 LTS sidecar (`engine/connector-bridge/bridge.mjs`), and
isolate it behind a stdin/stdout JSON-line adapter. Bundle `node.exe` in the
installer so users do not install Node. Run the sidecar only while monitoring
in live mode.

**Why not rewrite connectivity in Rust?** At evaluation time the credible Rust
options (TikTokLiveRust-style crates, `tiktok-signer`/RemakeLive wrappers and
similar projects) either:
- still depend on the same Euler Stream signing service or a separate
  signer/JA3 stack, so language purity does not remove the external dependency,
  and/or
- lag behind `tiktok-live-connector` in event coverage, reconnection fixes and
  maintenance activity, and
- would put an unproven protocol implementation at the centre of a product
  whose main risk is TikTok protocol compatibility.

`tiktok-live-connector` was already proven in the legacy app, is actively
maintained, covers every event the legacy product used plus shares/Fan Club,
and is the dependency the upstream community tests against TikTok changes.
Reliability and compatibility matter more than removing one small process.

**Alternatives considered**:
- Pure Rust connector: rejected for now (above). The adapter boundary keeps
  the door open: replacing the sidecar later only affects `connector.rs` and
  the bridge protocol.
- `tiktok-signer` / RemakeLive / custom signature server: these provide
  signing/anti-bot services, not a complete event client; adding one means an
  external account/API and terms to evaluate. `tiktok-live-connector` already
  supports an optional Euler Stream API key, exposed in Settings and stored
  separately in `secrets.json`. No external signing service is required for
  basic operation, and none is bypassed or reverse-engineered by this project.
- In-process Node in OBS: rejected; a connector crash or Node stall would take
  OBS down. A child process lets the engine kill and restart the bridge.

**Costs**: Node runtime is ~84 MB on disk (mostly compressed in the installer),
and a running bridge adds Node's memory only during live monitoring. That is
why the engine is idle for simulator mode and why the bridge exits when
monitoring stops. Pin upgrades are deliberate: `npm test` + Rust tests + a real
LIVE smoke test, with a scheduled upstream-watch workflow that only opens an
issue when npm has a newer version (never auto-merges).

**Licensing**: `tiktok-live-connector` is AGPL-3.0-only. It stays an isolated
sidecar, with the upstream source and our bridge source public. This is flagged
for project-owner confirmation before redistributing binaries; see
`docs/LICENSING.md`.

## 4. IPC over Windows named pipe (accepted)

**Decision**: newline-delimited JSON over a per-user Windows named pipe with a
per-launch random token, protocol version, 1 MiB frame cap, handshake timeout,
constant-time token comparison and bounded queues.

**Alternatives considered**:
- localhost WebSocket (legacy): any local process/browser page could connect;
  fixed or colliding ports; more overhead; no per-launch secret by default.
  Rejected.
- HTTP on localhost: same exposure concerns, request/response does not fit
  push events well.
- Shared memory / custom binary framing: fastest, but more unsafe/complex code
  and harder debugging for little gain at typical TikTok event rates
  (tens/sec). JSON at this volume is cheap; engine measured ~1 ms p99 IPC
  delivery in the active benchmark.
- stdin/stdout between plugin and engine: simple, but OBS modules have no
  stable console/stdio handles and lifecycle multiplexing is awkward.

**Trade-offs**: Windows named pipe requires platform-specific code (Unix
socket transport would be needed for a future Unix port). Token file lives in
the user's data folder; this protects against other users and casual local
processes, not against malware running as the same user. No network exposure.

## 5. Persistence: JSON config + SQLite history (accepted)

**Decision**: validated `config.json` (atomic write, lenient parse + broken-file
quarantine), separate `secrets.json` for the optional API key, SQLite for
sessions/events with WAL, `user_version` migrations, indexes and a batched
writer.

**Alternatives considered**:
- JSON files for everything including event history: would grow unbounded,
  rewrite the whole file per event or need a custom journal; rejected.
- SQLite for configuration too: config is a small settings document edited by
  UI and tests; a validated JSON file is simpler to inspect/back up, and
  separating secrets keeps the API key out of snapshots and exports.
- SQLx/ORM: unnecessary for three tables and a single writer task.

**Trade-offs**: legacy `dock-config.json`/`sound-config.json` are not imported
(small, frequently malformed and different semantics); users re-enter the
username once. `secrets.json` is protected with user-only ACL where supported,
but is not OS-keychain encrypted; that is documented as a limitation.

## 6. Update system: signed manifest + separate updater (accepted)

**Decision**: Ed25519-signed JSON manifest (embedded public key, key id,
package URL/SHA-256/size, component versions, min OBS, platform/arch,
mandatory/notes/timestamp). The updater is a separate Rust binary that verifies
before executing anything, downloads to staging, extracts with an allow-list
and zip-slip defence, waits for OBS exit (or explicitly closes/relaunches for
"Update now" while not streaming), then applies a journaled transaction with
backup, hash verification and rollback. Program Files installs use an elevated
helper started via UAC for the apply phase only; OBS is relaunched unelevated.

**Alternatives considered**:
- In-plugin download/install: cannot replace a DLL loaded into OBS; unsafe.
- Checksum only: a checksum hosted beside the package gives no authenticity;
  rejected.
- MSIX/Squirrel/Sparkle: still needs a custom OBS plugin layout and signing,
  adds runtimes, and does not handle OBS-specific LIVE-session protection.
- WiX: able to build MSI, but NSIS is lighter, supports per-user test builds
  and is already available in CI via Chocolatey.

**Trade-offs**: publishing updates requires a private signing key held by the
owner and two-stage channel publishing (app release + rolling `update-channel`
release). The repository contains the public key only; until the owner
configures the secret and publishes manifests, update checks fail cleanly and
the app continues to work. We cannot validate a real official-signed GitHub
round trip without that key; the full update flow was validated with a
test-signed manifest and local server in `tests/integration/updater-e2e.mjs`,
and signature tamper cases in unit tests.

## 7. Windows installer: NSIS with bundled Node runtime (accepted)

**Decision**: NSIS 3 script with production (per-machine, Program Files +
ProgramData, Add/Remove Programs) and `/DTLD_TEST_INSTALL` per-user test mode.
Payload includes plugin DLL, engine, updater, bridge + production
`node_modules`, Node 22.24.0 `node.exe` with license, sounds, licenses,
`uninstall.exe` and install info. Update zip excludes Node runtime,
`node_modules` and updater (they do not change with app updates).

**Alternatives considered**: Inno Setup (fine, but NSIS was chosen for small
installers and test-mode compile switch); portable-only zip (no uninstall
registration); MSI (heavier). `node.exe` is fetched from nodejs.org with
SHA-256 verification against `SHASUMS256.txt`.

## 8. Testing and CI decisions (accepted)

- Real compiled binaries are tested end-to-end over the real named pipe; only
  the connector bridge is replaced in the reconnect-failure scenario (with a
  clearly labelled fake bridge) to exercise backoff deterministically.
- Qt tests run offscreen via CTest, which prepends the Qt `bin` directory to
  `PATH` so DLLs resolve on a clean machine.
- Installer tests use the non-admin NSIS test build and copied OBS folders
  under `%TEMP%`; they never touch the real OBS installation or ProgramData.
- Snapshot/memory benchmarks sample the OS process table with PowerShell; real
  numbers and raw JSON are committed under `tests/performance/results/`.
- CI runs on `windows-latest` with Qt 6.8.3, OBS Studio (Chocolatey), matching
  OBS source headers, Node 22 and NSIS, runs all unit/integration tests,
  packages and builds/test installers. The release workflow additionally signs
  and publishes manifests only when `TLD_RELEASE_SIGNING_KEY` exists.

## 9. Decisions that remain with the project owner

1. **AGPL sidecar redistribution**: confirm that shipping the isolated
   `tiktok-live-connector` sidecar under AGPL-3.0-only is acceptable for the
   planned GitHub release and binary distribution (and how source offers will
   be kept available).
2. **Update signing key**: generate or import the Ed25519 key whose public half
   matches `RELEASE_PUBLIC_KEY_B64` (or rotate it deliberately), store the
   private key only in the GitHub secret `TLD_RELEASE_SIGNING_KEY`, and decide
   who can publish manifests.
3. **Trademark/name**: confirm the repository/release naming is acceptable
   with respect to TikTok's brand guidelines (the project is explicitly
   unofficial).
