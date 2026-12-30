// Measures the real tld-engine.exe process: startup, CPU, memory, I/O and
// event-to-IPC latency. Runs on Windows because the engine uses Windows named
// pipes. All numbers come from the OS process table and the real IPC stream.
//
// Usage:
//   node tests/performance/engine-bench.mjs idle [seconds] [output.json]
//   node tests/performance/engine-bench.mjs active [seconds] [output.json]

import { execFile } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';
import { performance } from 'node:perf_hooks';
import { EngineHarness, sleep } from '../integration/helpers.mjs';

const execFileAsync = promisify(execFile);

if (process.platform !== 'win32') {
  console.error('This benchmark requires Windows (named pipes + PowerShell process sampling).');
  process.exit(2);
}

const mode = process.argv[2] === 'active' ? 'active' : 'idle';
const durationSec = Math.max(5, Number(process.argv[3] || 20));
const outFile = process.argv[4] || '';

async function queryPowerShell(script) {
  // Asynchronous on purpose: a synchronous child would freeze Node's event
  // loop and inflate the event-to-IPC latency numbers below.
  const { stdout } = await execFileAsync(
    'powershell.exe',
    ['-NoProfile', '-NonInteractive', '-Command', script],
    { encoding: 'utf8', windowsHide: true, timeout: 20000 },
  );
  const raw = stdout.trim();
  return raw ? JSON.parse(raw) : null;
}

async function sampleProcess(pid) {
  const script = `
$ErrorActionPreference = 'Stop'
$p = Get-Process -Id ${pid}
$c = Get-CimInstance Win32_Process -Filter "ProcessId=${pid}"
[pscustomobject]@{
  workingSet = $p.WorkingSet64
  privateBytes = $p.PrivateMemorySize64
  peakWorkingSet = $p.PeakWorkingSet64
  cpuSec = $p.TotalProcessorTime.TotalSeconds
  threads = $p.Threads.Count
  handles = $p.HandleCount
  readBytes = if ($null -ne $c.ReadTransferCount) { [int64]$c.ReadTransferCount } else { 0 }
  writeBytes = if ($null -ne $c.WriteTransferCount) { [int64]$c.WriteTransferCount } else { 0 }
} | ConvertTo-Json -Compress`;
  return queryPowerShell(script);
}

const mb = (bytes) => Math.round((bytes / (1024 * 1024)) * 100) / 100;
const round = (value, digits = 2) => Number(value.toFixed(digits));

function percentile(sorted, p) {
  if (!sorted.length) return null;
  const index = Math.min(sorted.length - 1, Math.max(0, Math.ceil((p / 100) * sorted.length) - 1));
  return sorted[index];
}

const active = mode === 'active';
const harness = new EngineHarness({
  prefix: `bench-${mode}`,
  config: {
    schema: 1,
    username: '',
    connectorMode: active ? 'simulator' : 'live',
    autoReconnect: true,
    logLevel: 'warn',
    updates: {
      autoCheck: false,
      notify: false,
      channel: 'stable',
      manifestBaseUrl: 'https://github.com/kyaux0/tiktok-live-dock',
    },
  },
  env: active ? { TLD_SIM_INTERVAL_MS: '5' } : {},
});

let result = null;
try {
  const t0 = performance.now();
  await harness.start();
  const startupMs = performance.now() - t0;
  const pid = harness.child.pid;

  let connected = null;
  if (active) {
    const cmd = await harness.sendCommand('connect', { username: 'bench_creator', mode: 'simulator' });
    if (!cmd.ok) throw new Error(`connect failed: ${cmd.error}`);
    connected = await harness.waitForFrame('connection', (f) => f.connection.state === 'connected', 5000);
  }

  await sleep(2500);
  const pre = await sampleProcess(pid);
  const preWall = performance.now();
  const frameStart = harness.frames.length;
  const memorySamples = [{ tSec: 0, workingSetMb: mb(pre.workingSet), privateMb: mb(pre.privateBytes) }];

  const endAt = preWall + durationSec * 1000;
  let nextSampleAt = preWall + 5000;
  while (performance.now() < endAt) {
    const remaining = endAt - performance.now();
    await sleep(Math.max(10, Math.min(1000, remaining)));
    if (performance.now() >= nextSampleAt && performance.now() < endAt - 1500) {
      const s = await sampleProcess(pid);
      memorySamples.push({
        tSec: round((performance.now() - preWall) / 1000, 1),
        workingSetMb: mb(s.workingSet),
        privateMb: mb(s.privateBytes),
        cpuSec: round(s.cpuSec, 3),
      });
      nextSampleAt += 5000;
    }
  }

  const post = await sampleProcess(pid);
  const wallSec = (performance.now() - preWall) / 1000;
  const frames = harness.frames.slice(frameStart);
  const events = frames.filter((f) => f.type === 'event');
  const lastStats = frames.filter((f) => f.type === 'stats').at(-1)?.stats ?? null;
  const kinds = {};
  for (const e of events) kinds[e.event.kind] = (kinds[e.event.kind] || 0) + 1;

  const rawLatencies = events
    .map((f) => f.receivedAtMs - f.event.timestampMs)
    .filter((v) => Number.isFinite(v));
  // Rust's millisecond clock and Node's Date.now() can disagree by up to a
  // millisecond at a tick boundary. Clamp those to 0 ms rather than dropping
  // the samples, so every received event is represented in the percentiles.
  const clockSkewNegativeCount = rawLatencies.filter((v) => v < 0).length;
  const latencies = rawLatencies.map((v) => Math.max(0, v)).sort((a, b) => a - b);

  const cpuDelta = post.cpuSec - pre.cpuSec;
  const logicalCpus = os.cpus().length;
  const eventRate = events.length / wallSec;

  result = {
    benchmark: 'tld-engine',
    mode,
    timestampUtc: new Date().toISOString(),
    engineVersion: harness.frames.find((f) => f.type === 'welcome')?.engineVersion ?? null,
    host: {
      platform: os.platform(),
      release: os.release(),
      arch: os.arch(),
      logicalCpus,
      totalMemoryGb: round(os.totalmem() / 1024 ** 3, 2),
      node: process.version,
    },
    startupToFirstSnapshotMs: round(startupMs, 1),
    measuredDurationSec: round(wallSec, 2),
    process: {
      workingSetMb: mb(post.workingSet),
      privateMb: mb(post.privateBytes),
      peakWorkingSetMb: mb(post.peakWorkingSet),
      workingSetDeltaMb: mb(post.workingSet - pre.workingSet),
      privateDeltaMb: mb(post.privateBytes - pre.privateBytes),
      threads: post.threads,
      handles: post.handles,
      cpuSeconds: round(cpuDelta, 3),
      cpuPercentOneCore: round((cpuDelta / wallSec) * 100, 2),
      cpuPercentOfAllCores: round((cpuDelta / wallSec / logicalCpus) * 100, 2),
      readMb: mb(post.readBytes - pre.readBytes),
      writeMb: mb(post.writeBytes - pre.writeBytes),
      memorySamples,
    },
    workload: active
      ? {
          eventSource: 'built-in simulator (events marked source=simulated)',
          configuredTickMs: 5,
          eventsReceived: events.length,
          eventRatePerSec: round(eventRate, 1),
          statsFramesReceived: frames.filter((f) => f.type === 'stats').length,
          eventsByKind: kinds,
          latencyMs: latencies.length
            ? {
                samples: latencies.length,
                clockSkewNegativeCount,
                min: round(latencies[0], 2),
                p50: round(percentile(latencies, 50), 2),
                p95: round(percentile(latencies, 95), 2),
                p99: round(percentile(latencies, 99), 2),
                max: round(latencies[latencies.length - 1], 2),
                mean: round(latencies.reduce((a, b) => a + b, 0) / latencies.length, 2),
              }
            : null,
          engineEventsProcessed: lastStats?.eventsProcessed ?? null,
          connectionState: connected?.connection?.state ?? null,
        }
      : {
          eventSource: 'none (no monitoring started)',
          eventsReceived: events.length,
          lastStats: lastStats ? { viewers: lastStats.viewers, eventsProcessed: lastStats.eventsProcessed } : null,
        },
  };
} catch (err) {
  console.error(`FAIL engine-bench (${mode}): ${err.message}`);
  console.error(harness.diagnostics());
  process.exitCode = 1;
} finally {
  await harness.stop();
}

if (result) {
  console.log(JSON.stringify(result, null, 2));
  if (outFile) {
    mkdirSync(path.dirname(path.resolve(outFile)), { recursive: true });
    writeFileSync(outFile, `${JSON.stringify(result, null, 2)}\n`);
    console.error(`Wrote ${outFile}`);
  }
}
