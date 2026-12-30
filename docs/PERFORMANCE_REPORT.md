# Performance report

All numbers below come from real runs on the development machine on
2026-12-20 and are stored as raw JSON in `tests/performance/results/`.
Nothing is extrapolated or invented. Scripts and method notes are in
`tests/performance/README.md`.

## Environment

| Item | Value |
| --- | --- |
| OS | Windows 11 x64, build 10.0.26300 |
| CPU / RAM | 16 logical CPUs, 19.84 GB RAM |
| OBS Studio | 32.2.2 portable copy (runtime Qt 6.11.1; plugin built with Qt 6.8.3 and OBS 32.2.2 SDK) |
| Node.js | 22.24.0 bundled runtime for product/bridge/legacy runs; 24.19.0 for benchmark scripts |
| Builds | Rust release binaries (`cargo build --release --locked`), Qt plugin built by `scripts/build-all.ps1` |

## Summary against the performance goals

| Goal | Result | Status |
| --- | --- | --- |
| Incremental RAM for Rust engine + native plugin UI under idle workload, less than 50 MB | **33.96 MB private** / **44.55 MB working set** averaged in OBS (engine 5.34 MB private + 11.94 MB WS; OBS-side delta 28.61 MB private + 32.61 MB WS). Per-cycle combined private 34.29 / 33.62 MB | Met, with limited headroom |
| Negligible idle CPU | Engine alone: 0.11 % of one core (0.016 s over 13.8 s). Engine inside OBS idle: ~0.19 % of one core. OBS process itself used 17.3 % of one core (baseline) vs 24.2 % (with plugin) in 15 s minimized samples — a +6.9 pp difference whose cause was not isolated (see limitations) | Partly verified |
| No sustained background activity when idle | No Node process, no stats broadcast timer, no dock duration timer while no session; engine has 7 threads and 0 I/O in idle measurement | Met in measurements/code |
| Stable memory during sessions of 2+ hours | Not run as a real-time 2-hour soak; bounded queues/history and retention are unit-tested; 21 s simulator run grew +0.43 MB WS | **Not verified** |
| Responsive UI during event bursts | 1,140 simulated events over 21.2 s (53.7/s) processed with 104 stats frames and p99 event→IPC latency at 0 ms (timer resolution), max 13 ms; Qt offscreen dock tests pass | Partly verified (simulator, not LIVE bursts) |
| No meaningful interference with OBS | Five docks register, engine connects, idle OBS RAM delta 33.96 MB private (combined); OBS idle CPU difference not fully isolated | Partly verified |

## 1. Rust engine (`engine-idle.json`, `engine-active.json`)

### Idle (no monitoring, no Node sidecar)

Measured with `node tests/performance/engine-bench.mjs idle 12`.

| Metric | Value |
| --- | --- |
| Startup to first snapshot | 133.2 ms |
| Measured window | 13.76 s |
| Working set / private bytes | 11.76 MB / 5.34 MB |
| Peak working set | 11.76 MB |
| Memory growth over window | 0.00 MB |
| CPU | 0.016 s = **0.11 % of one core** (0.01 % of all 16 cores) |
| Threads / handles | 7 / 94 |
| Disk I/O (read / write) | 0 MB / 0 MB |

### Active (built-in simulator at 5 ms tick)

Measured with `node tests/performance/engine-bench.mjs active 20`. Every event
is marked `source: "simulated"`.

| Metric | Value |
| --- | --- |
| Startup to first snapshot | 146.6 ms |
| Measured window | 21.23 s |
| Simulator events received | 1,140 (53.7 events/s) |
| Events processed by engine | 1,603 |
| Event kinds received (frames) | comment 454, gift 228, join 114, follow 114, share 114, fan_club 114, like_milestone 2 (likes update statistics rather than emitting feed rows) |
| Stats frames sent to IPC client | 104 (~4.9/s) |
| Working set / private | 12.61 MB / 6.03 MB |
| Working set / private growth over window | +0.43 MB / +0.43 MB |
| Peak working set | 12.61 MB |
| CPU | 0.563 s = **2.65 % of one core** (0.17 % of all 16 cores) |
| Disk I/O | 0 MB read / 2.29 MB write |
| Threads / handles | 7 / 94 |
| Event→IPC latency | min 0 ms, p50 0 ms, p95 0 ms, p99 0 ms, mean 0.03 ms, max 13 ms |
| Latency clock skew | 769 negative values clamped to 0 (wall-clock stamping between async hops) |

Bottleneck at high event rates is Windows timer granularity for the simulator
(~54 events/s at a requested 5 ms tick), not engine processing: the engine
processed 1,603 events in about 0.56 CPU-seconds, including SQLite writes and
stats broadcast.

## 2. Legacy server (`legacy-idle.json`)

Legacy v3.x has no simulator/offline mode, so only idle/standby was measured.
A temporary copy of the legacy project (original untouched) was run with the
same bundled Node.js 22.24.0 for 20 s.

| Metric | Legacy Node server |
| --- | --- |
| Startup to HTTP 200 | 1,586.1 ms |
| Measured window | 20.37 s |
| Working set / private | 63.63 MB / 68.53 MB |
| Peak working set | 76.67 MB |
| Working set change over window | −11.48 MB (V8 GC/trim) |
| CPU | 0.094 s = **0.46 % of one core** |
| Threads / handles | 16 / 288 |
| Disk I/O | 0 / 0 MB |
| Shutdown | 69.8 ms |

Not included: legacy browser docks rendered inside OBS CEF; no legacy OBS
profile was set up here. Legacy active event processing was not benchmarked.

## 3. Native plugin inside OBS (`obs.json`)

Method: portable OBS copy, same config/profile, idle (no monitoring, no update
checks), fresh data dir per run, OBS minimized (verified `IsIconic` true for
every run), 15 s measurement after an 8 s settle. Order alternates between
cycles: cycle 1 baseline→plugin, cycle 2 plugin→baseline. No Node process runs
in either configuration.

### Averages

| Metric | Baseline OBS | OBS + plugin | Engine | Combined incremental |
| --- | --- | --- | --- | --- |
| Working set | 173.17 MB | 205.78 MB | 11.94 MB | **44.55 MB** (+32.61 OBS + 11.94 engine) |
| Private bytes | 240.86 MB | 269.48 MB | 5.34 MB | **33.96 MB** (+28.61 OBS + 5.34 engine) |
| CPU, % of one core | 17.26 % | 24.16 % | ~0.19 % | +6.9 pp OBS difference (not isolated) |

### Per-run values

| Run | Order | OBS WS | OBS private | OBS CPU % 1 core | Engine WS / private | Combined WS / private delta |
| --- | --- | --- | --- | --- | --- | --- |
| cycle 1 baseline | 1st | 173.56 MB | 240.93 MB | 16.81 % | — | — |
| cycle 1 plugin | 2nd | 206.27 MB | 269.87 MB | 24.88 % | 11.95 / 5.35 MB | +44.66 / +34.29 MB |
| cycle 2 plugin | 1st | 205.29 MB | 269.08 MB | 23.44 % | 11.93 / 5.34 MB | +44.45 / +33.62 MB |
| cycle 2 baseline | 2nd | 172.77 MB | 240.80 MB | 17.70 % | — | — |

Both cycles agree closely. The earlier debugging run showed why minimization
must be verified: an unminimized baseline uses ~195 MB WS and 11–30 % CPU and
produces misleading negative deltas. `obs-bench.ps1` now waits for a real
minimized main window and records `minimized` in the JSON.

### Plugin lifecycle from OBS logs (`obs.json`)

| Metric | with-plugin-1 | with-plugin-2 |
| --- | --- | --- |
| Docks registered | 5 | 5 |
| IPC connected (engine log `IPC client connected`) | yes | yes |
| Transient `Timed out connecting to the engine` before connect | 1 (0.21 s before connect) | 1 (0.21 s before connect) |
| OBS launch → docks registered | 14.59 s | 13.93 s |
| Plugin log `module loaded` → docks registered | 3.87 s | 4.05 s |
| OBS graceful shutdown (`CloseMainWindow`) | 1.60 s | 1.32 s |
| Engine exit after OBS close | 20.6 ms | 131.2 ms |
| OBS log `obs_init_module(tiktok-live-dock.dll)` | 1.03 ms | 0.26 ms |

OBS startup on this machine is slow (audio device init, Qt, OBS modules); the
plugin's own module init is about 1 ms. The plugin starts the engine before
the UI is ready, times out its first 800 ms connect attempt, retries, and the
engine logs an authenticated client ~0.2 s later. The initial timeout appears
only in the log as a warning; the UI reaches "IPC connected".

## 4. Live-mode sidecar footprint (`bridge-offline.json`)

This run starts the real engine in `live` mode with the real Node bridge
(Node.js 22.24.0 + `tiktok-live-connector@2.6.0`) for a nonexistent username
`tld_bench_offline_9f3k`. TikTok answers `user_not_found` (classified
`auth`, `retryable: false`), so the engine closes the bridge after the failed
lookup. The bridge was sampled every ~100 ms from spawn to exit.

| Metric | Engine | Bridge (while running) |
| --- | --- | --- |
| Window | 9.04 s | 1.64 s sampled (15 samples) |
| Working set | 12.56 MB | 71.72 MB last / 71.72 MB max |
| Private bytes | 5.76 MB | 84.14 MB last / 84.14 MB max |
| Threads / handles | — | 17 / 237 |
| CPU | 0.00 % one core (rounded) | 1.359 CPU-s total at last sample (includes startup before first sample); 0.218 s over the 1.64 s sampled span = 13.29 % of one core |
| Disk I/O | 0 MB read / 0.02 MB write | not sampled |
| Combined at bridge's last running sample | — | 84.28 MB WS / 89.90 MB private |
| After `disconnect` | stays alive | exits; `bridgeGoneAfterDisconnect: true` |

**Scope of this number**: it is the live-mode connect startup footprint, not
steady-state memory during an active LIVE stream (unavailable here). It shows
(a) Node + connector is the dominant memory user when live monitoring runs,
about 84 MB private while connecting, and (b) the bridge is closed again when
a permanent error occurs — no idle Node process remains. Node does not run at
all in idle or simulator mode.

## 5. Targets, bottlenecks and limitations

- **Idle RAM target (<50 MB)** is met at 33.96 MB private / 44.55 MB working
  set combined, but headroom is modest. Most of the increase is inside OBS
  (28.61 MB private) after loading the plugin and creating five Qt docks;
  the Rust engine adds 5.34 MB private. Reducing dock widget count or lazy
  dock creation would be the next optimization if lower idle RAM is required.
- **Idle CPU**: engine CPU is 0.11 % of one core alone and ~0.19 % inside OBS.
  The OBS process itself measures 17–24 % of one core while minimized (OBS's
  own audio/render/Qt threads). The +6.9 pp OBS-side difference between
  baseline and plugin samples was consistent in both cycles but was not
  profiled per thread; plugin code has no active timer while idle (no session:
  duration timer stopped, no stats frames, no reconnect timer). Treat the
  OBS-side CPU delta as an open profiling item rather than a proven zero-cost.
- **No 2-hour soak** was run. Bounded queues, retained-event limits, session
  retention and WAL batching are covered by unit/integration tests, and the
  21 s active run grew 0.43 MB, but a multi-hour soak with real LIVE traffic
  remains a release recommendation.
- **No real LIVE benchmark**: throughput and latency numbers use the built-in
  simulator. Real event rate depends on TikTok/chat activity; the bridge adds
  JSON parsing and IPC overhead not captured in the simulator run.
- **Legacy comparison is incomplete**: legacy idle covers only its Node
  server, not CEF browser docks or legacy OBS; active legacy processing was
  not measured. Do not read this as a full end-to-end legacy vs v4 speedup.
- **GPU activity** was not measured separately. The Qt docks have no
  continuous animations; OBS's own GPU usage dominates and was not isolated.
- **Dock close/reopen, hidden-dock refresh, engine crash/restart, reconnect
  backoff** are verified by Qt/integration tests, not by performance timing.
- Raw JSON keeps per-sample memory, plugin log lines and engine log tails so
  these numbers can be audited or re-measured.
