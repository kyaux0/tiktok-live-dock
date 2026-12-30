# Performance benchmarks

These scripts run real processes on the host and write raw measurements to
`results/*.json`. The numbers in `docs/PERFORMANCE_REPORT.md` come from the
committed JSON files; do not round them up or edit them by hand.

Environment used for the committed results: Windows 11 x64 (10.0.26300),
16 logical CPUs, 19.84 GB RAM, OBS Studio 32.2.2 portable, Node.js 22.24.0
(bundled runtime) and Node.js 24.19.0 for benchmark tooling. Builds are
release (`cargo build --release --locked`). In the committed JSON files, local
machine paths in log/path fields are replaced with placeholders (`<TEMP>`,
`<REPO>`, `<USERPROFILE>`); measured values are unchanged.

| Script | What it measures | Output |
| --- | --- | --- |
| `engine-bench.mjs idle [sec] [out]` | `tld-engine.exe` started and left idle with no monitoring (no Node process) | `results/engine-idle.json` |
| `engine-bench.mjs active [sec] [out]` | Engine with simulator at `TLD_SIM_INTERVAL_MS=5`; throughput, CPU/RAM, event→IPC latency | `results/engine-active.json` |
| `legacy-bench.ps1` | Legacy v3.x Node server copied to a temp dir, run with bundled Node 22.24.0, idle HTTP standby | `results/legacy-idle.json` |
| `obs-bench.ps1` | Portable OBS copy: plugin-free baseline vs plugin + engine, alternating order, averaged over repeats. Idle (no monitoring) | `results/obs.json` |
| `bridge-bench.mjs [sec] [out]` | Live-mode engine with the real Node bridge monitoring a nonexistent/offline user (retry/backoff path) | `results/bridge-offline.json` |

## Commands

```powershell
# From the repository root, after `cargo build --release --locked` in engine\
node tests\performance\engine-bench.mjs idle 12 tests\performance\results\engine-idle.json
node tests\performance\engine-bench.mjs active 20 tests\performance\results\engine-active.json

# Legacy: point at a copy of the legacy repo and the bundled node.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tests\performance\legacy-bench.ps1 `
  -LegacyRoot "C:\temp\legacy-probe" -NodeExe "C:\temp\node\node.exe" -DurationSec 20 `
  -OutFile tests\performance\results\legacy-idle.json

# OBS: -ObsRoot is a portable OBS copy; the script installs the current dist payload,
# makes a plugin-free copy and alternates baseline/plugin runs.
powershell -NoProfile -ExecutionPolicy Bypass -File tests\performance\obs-bench.ps1 `
  -ObsRoot "C:\temp\obs-studio" -PayloadDir "dist\payload" -DurationSec 15 -Repeats 2 `
  -OutFile tests\performance\results\obs.json

# Live-mode sidecar overhead (contacts TikTok for a nonexistent user; no LIVE needed)
node tests\performance\bridge-bench.mjs 15 tests\performance\results\bridge-offline.json
```

`legacy-bench.ps1` requires the legacy project outside this repository; the
committed legacy result was measured from a temporary copy and no legacy code
is a dependency of this project. The OBS script needs the built `dist\payload`
(`scripts\package.ps1`) and a portable OBS copy; it launches OBS minimized,
closes it gracefully with `CloseMainWindow`, deletes the crash sentinel before
each launch and uses fresh data directories per run.

## Method notes and limitations

- **Working set vs private bytes**: working set includes shared pages and is
  noisy; private bytes are the better indicator of plugin-only memory. OBS
  incremental values are `(OBS with plugin − baseline OBS) + tld-engine`.
- **OBS baseline variance**: OBS itself uses 100+ MB and noticeable idle CPU
  for its own audio/video/render threads. CPU differences of a few percentage
  points of one core between 15 s OBS runs are within observed run-to-run
  variance; the engine's own CPU is measured directly.
- **Artifact scope**: OBS incremental RAM covers the plugin DLL loaded into
  OBS and `tld-engine.exe`; the Node sidecar is not started in idle/simulator
  mode and is measured separately by `bridge-bench.mjs`.
- **Legacy scope**: the legacy idle result covers only its Node server. Legacy
  browser docks run inside OBS CEF and were not set up in a legacy OBS
  profile here, so that overhead is not included. No legacy active LIVE
  session was benchmarked.
- **Startup time**: OBS startup-to-docks includes OBS's own module loading
  (`obs_init_module` for the plugin is sub-millisecond in the OBS log); plugin
  startup-to-dock-registration is read from the plugin's log timestamps. The
  engine reaches its first IPC snapshot ~133 ms after launch.
- **Transient IPC timeout**: the plugin logs `Timed out connecting to the
  engine` once during early OBS startup and then connects within ~0.2 s
  (`IPC client connected` in the engine log). This is a retry, not a failure;
  it is visible in `obs.json` (`pluginTimeoutCount: 1`, `ipcConnected: true`).
- **Latency clock skew**: the simulator stamps events with wall-clock time and
  the benchmark computes latency from timestamps that can differ slightly
  between async hops; negative values are clamped to 0 and counted
  (`clockSkewNegativeCount`). Treat p50/p95 as "sub-millisecond/0 ms at timer
  resolution" and max as the useful tail figure.
- **Live TikTok event stream** was not benchmarked: no active LIVE session was
  available. `bridge-offline.json` covers the real bridge process during
  retry/backoff for a nonexistent user, not an active stream.
- **Two-hour stability** was not run end-to-end in real time. Evidence for
  bounded memory: engine idle and active samples, bounded queues/history,
  retention/debounce tests, and the simulator throughput run. A multi-hour soak
  test remains recommended before a production release.
- GPU activity is not separately measurable here; the native Qt docks draw no
  continuous animations and OBS's own GPU rendering dominates. Dock
  close/reopen, hide/refresh, engine crash/restart and reconnect behavior are
  covered by Qt and integration tests rather than latency benchmarks.
