# Event simulator

The Rust engine has a built-in synthetic event source for testing without a
real TikTok LIVE session. It never opens a network connection, and every event
it produces is labelled `source: "simulated"` (the UI shows `SIM` and counts
`simulatedEvents` separately from `realEvents`).

## In OBS

1. Open **TikTok LIVE: Session**.
2. Enter any valid username (for example `sim_creator`).
3. Select **Simulator (test events)** as Connector.
4. Click **Start monitoring**. The connection pill shows the simulator mode,
   Activity/Alerts rows carry `SIM`, and Statistics track simulated events.
5. Use **Stop monitoring** when done.

Simulator mode covers comments, gifts (including streak updates and the streak
end that is actually counted), likes, joins, follows, shares, Fan Club events,
room viewer updates and derived like milestones. The deterministic 12-step
cycle guarantees every family appears quickly; delays are 1–5000 ms via
`TLD_SIM_INTERVAL_MS` (default 180 ms, environment variable read by the engine).

## Command line runner

With a built release engine (`cd engine && cargo build --release --locked`):

```powershell
# 20 seconds of human-readable simulated events
node tests\simulator\simulate-events.mjs

# 10 seconds, newline-delimited JSON objects with simulated=true
node tests\simulator\simulate-events.mjs --seconds 10 --json

# Faster tick (1 ms minimum, Windows timer granularity applies)
node tests\simulator\simulate-events.mjs --seconds 5 --interval 5
```

The script launches the real engine over a temporary named pipe and data
directory, starts simulator monitoring through the real IPC `connect` command,
prints events until the duration ends, checks that `realEvents` stays 0, then
stops and cleans up. Output lines start with `[SIMULATED ...]` so they cannot
be mistaken for real LIVE data.

## Automated coverage

- `tests/integration/engine-e2e.mjs` uses the simulator to verify handshake,
  auth rejection, malformed frames, event normalization, statistics, sessions,
  configuration and clean shutdown.
- `tests/integration/engine-reconnect-e2e.mjs` covers connection failures and
  reconnection using a test-only fake bridge (no TikTok contact).
- `tests/performance/engine-bench.mjs active` measures event throughput and
  event-to-IPC latency with the simulator.
- `tests/integration/updater-e2e.mjs` covers update verification, install,
  rollback and recovery.

Real TikTok connectivity cannot be simulated by this source; it is covered by
bridge unit tests (mocked connector) and must be smoke-tested against an
actual LIVE session before release (see `docs/UPSTREAM_COMPATIBILITY.md`).
