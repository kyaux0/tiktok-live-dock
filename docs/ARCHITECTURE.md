# Architecture

TikTok LIVE Dock v4 has three processes with strict responsibilities:

1. **OBS plugin** (`tiktok-live-dock.dll`, C++/Qt 6) — presentation only.
2. **Engine** (`tld-engine.exe`, Rust/Tokio) — the single source of truth.
3. **Connector bridge** (Node.js 22, `bridge.mjs`, only in live mode) — a thin
   adapter around `tiktok-live-connector@2.6.0`.

A fourth executable, `tld-updater.exe`, is started only when the user installs
an update. It runs independently of OBS.

## 1. Component map

```text
OBS Studio (obs64.exe)
 ├─ tiktok-live-dock.dll
 │   ├─ EngineLauncher     spawns engine with launch arguments, parent PID = OBS
 │   ├─ EngineClient       QLocalSocket, hello/welcome handshake, token, reconnect backoff
 │   ├─ AppState           last snapshot + typed deltas, Qt signals
 │   ├─ SoundPlayer        QAudioSink/WAV playback in OBS process
 │   └─ Docks (Qt Widgets): Statistics, Activity, Alerts, Session, Settings
 │
 ├─ tld-engine.exe  ◄──── named pipe \\.\pipe\tiktok-live-dock-v4-<user-hash>
 │   ├─ actor loop (single owner of mutable state)
 │   ├─ IPC server (handshake auth, bounded frames, per-client bounded outbound queue)
 │   ├─ connector supervisor (generation IDs, backoff+jitter, state classification)
 │   ├─ simulator source (in-process, tagged simulated)
 │   ├─ stats aggregator + bounded recent-event deque
 │   ├─ SQLite writer task (rusqlite, WAL, batched transactions)
 │   ├─ config/secrets store (atomic writes, validation)
 │   └─ update manager (async check, updater launcher, status poll while active)
 │
 └─ (live mode, while monitoring) node.exe bridge.mjs  ◄── stdin/stdout JSON lines
       └─ tiktok-live-connector 2.6.0 ──► TikTok LIVE webcast WebSocket
```

Why the plugin has no network/database code: if OBS UI blocks or a dock is
hidden, event ingestion and persistence continue in the engine. A crash in the
Node connector cannot take down OBS. A plugin UI rebuild does not change the
data path.

## 2. Process lifecycle

- **Startup**: OBS loads the DLL during module init. During module post-load
  (`obs_module_post_load`) the plugin starts the engine and registers the five
  docks via `obs_frontend_add_dock_by_id`. OBS loads modules before it restores
  the saved dock layout (`DockState` in OBS `user.ini`), so the docks exist
  when OBS applies that layout; visible docks, positions and floating state
  persist across OBS restarts. On `OBS_FRONTEND_EVENT_FINISHED_LOADING` (after
  the restore) the plugin refreshes streaming state, logs the restored dock
  layout, and on the first run only reveals the Statistics dock. If the
  frontend is not ready during module load, registration retries at
  `FINISHED_LOADING` and from a 1.5 s fallback timer. The engine is started with:
  `--data-dir`, `--pipe`, `--parent-pid <OBS pid>`, `--obs-pid`, `--obs-exe`,
  `--obs-root`, `--plugin-data-dir`, `--obs-version`, `--plugin-version`,
  `--stay-alive`.
- **Engine single instance**: `tld-engine` takes a per-pipe lock; a second
  launch exits with code 3 quietly, avoiding duplicate engines on plugin retry.
- **Engine readiness**: writes a random 256-bit token to
  `<data-dir>/engine.token` (user-only ACL where supported), opens the pipe,
  then accepts connections. Plugin reads the token directly (same user).
- **Parent watch**: the engine polls the OBS PID (default every second) and
  shuts down cleanly when OBS disappears (`parent process exited`). If there
  are no IPC clients it waits `--grace-ms` (default 10 s) before exiting; the
  plugin passes `--stay-alive` and relies on OBS parent death so dock reloads
  do not kill an active session.
- **Shutdown**: OBS module unload stops timers, closes the socket, kills the
  engine only if still running, and frees docks. The engine ends the active
  session (writing its summary), flushes the SQLite writer, stops the bridge,
  and removes runtime files (`runtime.json`, token). Bridge processes exit on
  stdin EOF and are also terminated on engine shutdown.
- **Crash recovery**: if the engine dies, the plugin shows "Engine offline —
  reconnecting…", retries with capped backoff, and the engine restores
  configuration and session history from disk. If the plugin reconnects, it
  receives a fresh snapshot. If OBS dies, the engine exits through the parent
  watch; the updater refuses to overwrite files while OBS/engine is running.

## 3. IPC protocol (version 1, Windows named pipe)

- **Transport**: Windows named pipe `\\.\pipe\tiktok-live-dock-v4-<fnv1a32(lowercase username)>`.
  Tests/portable setups can override the name with `TLD_PIPE_NAME`. No TCP or
  UDP socket is opened by plugin or engine.
- **Framing**: UTF-8 newline-delimited JSON, one object per line. Maximum frame
  is 1 MiB on both sides; oversized frames are rejected. Malformed JSON returns
  an error frame; repeated bad frames (limit 8 before auth, 20 after) close the
  connection.
- **Handshake**: the first client frame must be
  `{"type":"hello","protocol":1,"token":"…","client":"obs-plugin","clientVersion":"4.0.0","obsVersion":"32.2.2"}`.
  The token comparison is constant-time. Wrong token → `error` code
  `auth_failed` and the pipe closes; wrong protocol → `protocol_mismatch`.
  Only after auth does the engine send `welcome` and a full `snapshot`.
- **Token**: 32 random bytes from the OS RNG, base64url, regenerated each
  engine launch, never logged or sent in snapshots. The token file lives in the
  user data folder. This is local authentication against other local processes
  guessing the pipe, not a boundary against malware running as the same user.
- **Serialization**: serde with camelCase fields; Rust enums are internally
  tagged by `type` (`snake_case`). Protocol version is exchanged in `hello`,
  `welcome` and `snapshot`; mismatches are rejected instead of guessed.
- **Client → engine**: `ping`, `command` (`{id, name, args}`) with commands for
  `get_snapshot`, `connect`, `disconnect`, `set_config`, `set_api_key`,
  `clear_sessions`, `clear_events`, `check_update`, `download_update`,
  `update_check` responses etc. Each command gets `command_result {id, ok, error?}`.
- **Engine → client**: `welcome`, `snapshot`, `stats`, `event`, `connection`,
  `config`, `update`, `notice`, `sessions`, `resync`, `pong`,
  `command_result`, `error`. `snapshot` is the complete resumable state;
  incremental frames are advisory and a `resync`/snapshot corrects any gap.
- **Backpressure**: each client has a bounded outbound queue. If a slow client
  falls behind, frames are dropped/coalesced and the client receives a fresh
  snapshot rather than growing engine memory without bound. Outbound writes
  are flushed per frame; stats frames are throttled at the engine.
- **Restart**: plugin uses `QLocalSocket` with bounded connect timeout (800 ms)
  and handshake timeout (6 s), retrying with backoff. Transient "timed out
  connecting" during engine cold start resolves on retry (covered by logs and
  Qt tests).

## 4. TikTok connectivity adapter

- **Interface**: the engine talks to an adapter that emits status/room-info/raw
  event messages; normalization into `LiveEvent` is in Rust and shared by real
  and simulator sources.
- **Live mode**: the engine locates `node.exe` and `connector-bridge/bridge.mjs`
  (bundled plugin data directory, or environment overrides `TLD_NODE_PATH`,
  `TLD_BRIDGE_DIR` for tests), starts it on demand, sends `connect` with the
  username and optional Euler Stream API key over stdin, and reads JSON lines
  from stdout. The API key is passed only via the bridge's environment/command
  message and is redacted from errors/logs.
- **Bridge** (`engine/connector-bridge/bridge.mjs`): imports
  `tiktok-live-connector` with `enableExtendedGiftInfo: false`, subscribes to
  chat, gift, like, member, follow, share, fan-club, room-user and stream-end
  events, flattens connector objects to small JSON payloads, classifies errors
  (offline, invalid username, rate-limit, auth/API key, network, configuration)
  and reports them as typed status frames. It never logs the API key. Closing
  stdin exits the process.
- **Simulator**: `connectorMode: "simulator"` spawns an in-process synthetic
  source in the engine (deterministic cycle over chat, gifts, like, member,
  follow, share, Fan Club, room user; configurable tick `TLD_SIM_INTERVAL_MS`,
  clamp 1–5000 ms). Every event is marked `source: "simulated"` and counted in
  `simulatedEvents`, never `realEvents`. It never contacts TikTok.
- **Normalized events**: `LiveEvent` carries `id`, `kind`, `timestampMs`,
  `source` (`real`, `simulated`, `derived`, `system`), optional user
  `{id, nickname}`, and kind-specific fields (text, gift `{id,name,repeatCount,
  diamondCount,countedAmount,coins,streakable,repeatEnd}`, like counts, viewer
  count, milestone, detail). User text is sanitized/limited; malformed payloads
  are ignored safely.
- **Reconnect**: the supervisor classifies connector failures. Retryable
  failures (network, rate-limit, temporary stream end, backend crash) use
  exponential backoff with jitter and a cap; permanent failures (invalid
  username, missing API key/auth, offline user unless retry is useful) stop or
  use the configured policy. Each connection attempt has a generation ID, so
  late events/status from a superseded bridge are dropped. A user stop cancels
  timers and kills the bridge. Auto-reconnect is a setting.
- **Stated limits**: TikTok's webcast protocol is unofficial. Signing/anti-bot
  challenges are handled by `tiktok-live-connector`/Euler Stream; the optional
  API key raises limits and enables signing services where offered. No
  password or cookie is requested, and no security mechanism is bypassed by
  this project. Extended gift metadata stays disabled (as in legacy) to avoid
  extra signing requirements.

## 5. Statistics, events, sessions

- **Stats**: single `Stats` struct updated by events: viewers (latest room
  value), peak viewers, likes total, total followers (nullable), new followers,
  gifts count, coins, estimated USD = coins × configured coin value, session
  start/duration, events processed split into real/simulated, top 5 gifters.
  Derived like milestones are emitted when configured; they are `source:
  "derived"` events.
- **Bounded memory**: recent events deque capped (200 in snapshot; full history
  in SQLite), dedupe ID set bounded, IPC queues bounded, connector payload
  limits enforced.
- **Sessions**: starting monitoring opens a DB session row; stop/disconnect/
  engine shutdown ends it with reason and final stats. A crash leaves the row
  without `ended_ms`, which is shown as active/unknown in history.
- **Retention**: event rows older than `eventRetentionDays` or beyond
  `maxStoredEvents` are pruned; sessions older than `sessionRetentionDays` are
  pruned. Changed limits are applied when saved; maintenance also runs at
  engine start and periodically.

## 6. Persistence layout

```text
<data-dir>/                    default %LOCALAPPDATA%\TikTokLIVEDock
  config.json                  validated, atomic writes (temp + rename)
  docks-introduced.flag        first-run Statistics dock reveal marker
  (OBS dock layout)            <OBS user config>/user.ini [BasicWindow] DockState
  secrets.json                 optional Euler Stream API key, user-only ACL, never in snapshots/logs
  tld.db (+ -wal, -shm)        sessions and events, user_version schema migrations
  engine.token                 per-launch IPC token (removed on clean shutdown)
  runtime.json                 pid/pipe/version for diagnostics (no secrets)
  last-exit.json               {"clean":true} written on clean shutdown; removed on startup
  update-status.json           present while the updater runs; progress/final state
  updates/                     install journal (install-journal.json), backups/staging
  logs/engine.log.YYYY-MM-DD   rolling tracing log
  docks-introduced.flag        first-run dock reveal marker
```

SQLite runs in WAL mode with `synchronous=NORMAL` and `foreign_keys=ON`. A
dedicated blocking writer task batches inserts (`MAX_BATCH 200`, flush interval
250 ms) in short transactions. Schema changes use `PRAGMA user_version`
(current 1). If the database cannot be opened, the engine falls back to an
in-memory DB and reports the condition rather than crashing.

## 7. Update architecture and trust boundaries

```text
engine ── check (HTTPS) ──► manifest <base>/releases/download/update-channel/<channel>.json
   │                           │ Ed25519 signature + version/channel/platform checks
   │ user chooses action       ▼
   └─ spawn tld-updater ──► download package ──► size + SHA-256 check
                              extract with allow-list + zip-slip defence
                              wait for OBS exit (or close only on explicit "Update now", deferred if streaming)
                              apply transaction (journal, backup, verify hashes, rollback on failure)
                              optional elevated helper for Program Files; OBS relaunched unelevated
```

- **Trust root**: Ed25519 public key embedded in `tld-update-core`
  (`RELEASE_PUBLIC_KEY_B64`). SHA-256 alone is never accepted as authenticity;
  manifests must verify against the embedded key and key id.
- **Manifest validation**: schema, version ordering, channel, platform
  `windows`, architecture `x64`, minimum OBS version, package URL (HTTPS or
  localhost for tests), size cap, notes limit, mandatory flag, timestamp.
- **Download safety**: package size enforced (max 512 MiB), SHA-256 recomputed;
  extraction allow-list for `obs-plugins/64bit/tiktok-live-dock.dll` and
  `plugin-data/**`, normalized paths, entry/file/total size caps, required
  components check.
- **Install transaction**: staging + backup directory + journal; copies
  verified by hash; failures roll back from backups; interrupted transactions
  are recovered on next run (`--recover-only`, and engine startup status if
  journal exists). The updater never copies over a loaded DLL while OBS is
  running.
- **LIVE protection**: engine receives OBS streaming state from the plugin
  (`streamingActive`) and, when streaming, defers disruptive "Update now" to
  install on exit; the plugin UI offers "Update now" and "Install on OBS exit".
  OBS is closed only when the user explicitly chooses "Update now" while not
  streaming; the updater relaunches OBS after success.
- **Key management**: private key is not stored in the repository. See
  `docs/RELEASING.md`.

## 8. UI architecture

- **AppState** (QObject, UI thread) stores the last snapshot and typed deltas;
  worker threads/network never touch widgets. `EngineClient` runs on its own
  thread or uses queued signals (see `app-state.cpp` / `engine-client.cpp`).
- Docks subscribe to specific `AppState` signals (`statsChanged`,
  `connectionChanged`, `configChanged`, `updateChanged`, …). Each dock updates
  only the labels/rows affected; event rows are queued and appended in batches
  (Activity/Alerts use bounded row collections and a timer flush, not full
  table rebuilds per event). Hidden docks skip visual work because widget
  updates are cheap/no-op while hidden and no timers repaint them except the
  one-second session-duration label in Statistics; state remains accurate in
  the engine.
- **Theme**: dark-mode-first Qt stylesheet (`theme.cpp`), compact spacing,
  monospace/tabular numbers for metrics, minimum widths ~290–320 px, scrollable
  Settings, high-contrast text. No QML/WebEngine/animations.
- **Docks**:
  - Statistics: update banner, username/status pill, subline mode/room, 6 stat
    cards, top gifters, event counter summary, engine/IPC status footer.
  - Activity: filter combo, SIM legend, virtualized table (`QTableView` with
    custom model) with time/type/user/detail columns; newest events appended in
    batches; filters do not rebuild the underlying state.
  - Alerts: bounded list of alert cards filtered by config; joins expire on a
    timer; visual accent per event type.
  - Session: monitor panel (username, mode, Start/Stop, validation), connection
    panel, history table, stored-data clear buttons (confirmation), retention
    info.
  - Settings: validation + save/revert for stream/counting, alert filters and
    timing, sound cues (enable, sound pick, custom WAV browser, volume, test),
    API key save/remove, update settings/check, retention and log level.
- **Sounds**: `SoundPlayer` in the OBS process loads bundled WAVs or a validated
  custom `.wav`, enforces volume, and plays through Qt Multimedia (no browser
  autoplay rules). Cues are triggered by engine events; streakable gift sounds
  fire only on `repeatEnd` to avoid spam; errors are logged once per cue.
- **First run**: dock auto-reveal only for Statistics (`docks-introduced.flag`);
  OBS stores the layout from then on.

## 9. Failure modes and handling

| Failure | Behaviour |
| --- | --- |
| Engine slow to start | Plugin logs/timeouts connect, retries with backoff; UI shows "starting/offline" and recovers on next attempt |
| Engine crash | Plugin shows engine-offline, retries; state restored from disk; sessions closed best-effort; DB WAL recovers |
| OBS crash/kill | Engine parent-watch exits, ends session; no orphan engine; updater recovery journal handles interrupted installs |
| Bridge crash | Supervisor sees stream end/exit, classifies retryable, reconnects with generation increment and backoff |
| TikTok user offline / invalid username / rate limit / auth | Classified error shown in Session/Statistics; reconnect only where retryable; no tight retry loop |
| Network drop | Retryable network status; automatic reconnect if enabled; events deduped on reconnect replay |
| Malformed IPC frame / wrong token / wrong protocol | Error frame and/or close; engine survives; tests cover wrong token and malformed frames |
| Malformed TikTok payload | Normalizer ignores unknown/invalid fields safely; no panic |
| Corrupt `config.json` | Moved to `config.broken.json`, defaults loaded, notice logged; engine continues |
| Database open failure | Falls back to in-memory DB; logs error; app remains usable for the session |
| Update manifest bad signature/old version/platform | Check fails with clear error; nothing downloads or installs |
| Update download corrupt/wrong size | Updater aborts; staged files deleted; current install untouched |
| Install failure/interruption | Journal rollback restores previous DLL/plugin data; `--recover-only` in elevated helper for protected directories |
| OBS running during update install | Updater waits; "Update now" closes OBS only on explicit user action and not while streaming |
| Dock closed/hidden | Engine keeps processing; reopening shows current snapshot; Activity/Alerts repopulate from engine recent events/snapshot |

## 10. Resource bounds summary

- Engine threads: 2 Tokio worker threads + blocking DB writer + main; idle
  measured 7 threads, ~12 MB working set.
- Event history: bounded in memory and in SQLite (retention days + max rows).
- IPC: inbound frame cap 1 MiB, bounded client count and per-client outbound
  queue, bounded bad-frame count.
- Bridge: one Node process only while live monitoring; exits on stop/engine exit.
- Update: size limits for manifest, package, each extracted file, total
  unpacked bytes and entry count.

## 11. Cross-platform readiness

The Rust engine, updater core, release tool, bridge and Qt docks are mostly
platform-neutral, but v4.0 ships and is tested only for **Windows x64**:
- IPC uses Tokio `named_pipe` on Windows; `ipc.rs` is structured around
  `tokio::net::windows::named_pipe`, so Unix would need a matching Unix-socket
  transport behind the same framing/handshake.
- Paths and installer scripts are Windows-specific; process ACL and parent
  watching use Win32 APIs.
- The updater package layout and NSIS installer target Windows. A Linux/macOS
  port would need a tar/zip package format, signing manifest platform fields
  (already present), and platform-specific install locations and lifecycle
  supervision.

No Linux or macOS support is claimed or tested.
