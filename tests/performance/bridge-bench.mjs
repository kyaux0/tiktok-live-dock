// Measures live-mode engine + Node connector bridge overhead while monitoring
// a nonexistent TikTok user (no real LIVE needed; TikTok is contacted through
// the real bridge and answers user_not_found, a permanent/auth error).
//
// Because that error is non-retryable, the engine reaps the bridge after a few
// seconds. The bridge is sampled rapidly from the moment connect starts, so
// its figures describe startup/connect memory, not a steady-state active LIVE
// session. The engine is sampled over the whole window.
//
// Usage: node tests/performance/bridge-bench.mjs [seconds] [output.json]

import { execFile } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';
import { performance } from 'node:perf_hooks';
import { EngineHarness, REPO_ROOT, sleep } from '../integration/helpers.mjs';

const execFileAsync = promisify(execFile);
const seconds = Math.max(5, Number(process.argv[2] || 15));
const outFile = process.argv[3] || '';
if (process.platform !== 'win32') {
  console.error('This benchmark requires Windows.');
  process.exit(2);
}

const mb = (bytes) => {
  const n = Number(bytes);
  return Number.isFinite(n) ? Math.round((n / (1024 * 1024)) * 100) / 100 : null;
};
const round = (v, d = 2) => {
  const n = Number(v);
  return Number.isFinite(n) ? Number(n.toFixed(d)) : null;
};

async function psJson(script, timeout = 20000) {
  const { stdout } = await execFileAsync(
    'powershell.exe',
    ['-NoProfile', '-NonInteractive', '-Command', script],
    { encoding: 'utf8', windowsHide: true, timeout },
  );
  const raw = stdout.trim();
  return raw ? JSON.parse(raw) : null;
}

function processScript(pid) {
  return `
$ErrorActionPreference = 'Stop'
$p = Get-Process -Id ${pid}
$c = Get-CimInstance Win32_Process -Filter "ProcessId=${pid}"
[pscustomobject]@{
  pid = ${pid}; workingSet = $p.WorkingSet64; privateBytes = $p.PrivateMemorySize64;
  peakWorkingSet = $p.PeakWorkingSet64; cpuSec = $p.TotalProcessorTime.TotalSeconds;
  threads = $p.Threads.Count; handles = $p.HandleCount;
  readBytes = if ($null -ne $c.ReadTransferCount) { [int64]$c.ReadTransferCount } else { 0 };
  writeBytes = if ($null -ne $c.WriteTransferCount) { [int64]$c.WriteTransferCount } else { 0 }
} | ConvertTo-Json -Compress`;
}

async function findBridgePid(enginePid) {
  const script = `
$procs = @(Get-CimInstance Win32_Process -Filter "Name='node.exe'" -ErrorAction SilentlyContinue | Where-Object {
  ($_.ParentProcessId -eq ${enginePid}) -or ($_.CommandLine -and $_.CommandLine -match 'connector-bridge')
})
if ($procs.Count -eq 0) { 'null' } else {
  [pscustomobject]@{ pid = [int]$procs[0].ProcessId; commandLine = $procs[0].CommandLine } | ConvertTo-Json -Compress
}`;
  return psJson(script);
}

// One PowerShell process discovers the engine's node.exe child and samples it
// every ~100 ms until it exits, returning one JSON object per line. Starting
// this immediately after `connect` matters: the bridge lives only a few
// seconds for a nonexistent user, and separate PowerShell startups per query
// would miss it.
async function sampleBridgeChild(enginePid, timeoutMs = 25000) {
  const script = `
$ErrorActionPreference = 'SilentlyContinue'
$target = 0
$discoverUntil = (Get-Date).AddSeconds(12)
while ($target -eq 0 -and (Get-Date) -lt $discoverUntil) {
  $child = Get-CimInstance Win32_Process -Filter "Name='node.exe'" | Where-Object { $_.ParentProcessId -eq ${enginePid} } | Select-Object -First 1
  if ($child) { $target = [int]$child.ProcessId; break }
  Start-Sleep -Milliseconds 30
}
if ($target -ne 0) {
  for ($i = 0; $i -lt 300; $i++) {
    try {
      $p = Get-Process -Id $target -ErrorAction Stop
      $row = [pscustomobject]@{
        tUtc = [DateTime]::UtcNow.ToString('o'); pid = $target;
        workingSet = $p.WorkingSet64; privateBytes = $p.PrivateMemorySize64;
        peakWorkingSet = $p.PeakWorkingSet64; cpuSec = $p.TotalProcessorTime.TotalSeconds;
        threads = $p.Threads.Count; handles = $p.HandleCount
      }
    } catch { break }
    $row | ConvertTo-Json -Compress
    Start-Sleep -Milliseconds 100
  }
}`;
  try {
    const { stdout } = await execFileAsync(
      'powershell.exe',
      ['-NoProfile', '-NonInteractive', '-Command', script],
      { encoding: 'utf8', windowsHide: true, timeout: timeoutMs, maxBuffer: 4 * 1024 * 1024 },
    );
    const parsed = [];
    for (const line of stdout.split(/\r?\n/)) {
      const t = line.trim();
      if (!t.startsWith('{')) continue;
      try { parsed.push(JSON.parse(t)); } catch { /* ignore non-JSON noise */ }
    }
    if (parsed.length === 0) console.error(`[bridge-bench] sampler produced no samples. stdout=${JSON.stringify(stdout.slice(0, 400))}`);
    return parsed;
  } catch (err) {
    const so = String(err.stdout || '');
    const parsed = [];
    for (const line of so.split(/\r?\n/)) {
      const t = line.trim();
      if (!t.startsWith('{')) continue;
      try { parsed.push(JSON.parse(t)); } catch { /* ignore */ }
    }
    if (parsed.length > 0) return parsed;
    console.error(`[bridge-bench] sampler failed: ${err.message.split('\n')[0]} stderr=${JSON.stringify(String(err.stderr || '').slice(0, 300))}`);
    return [];
  }
}

const bundledNode = path.join(
  process.env.TEMP || os.tmpdir(),
  'tld-node-runtime', 'extract', 'node-v22.24.0-win-x64', 'node.exe',
);
const runtimePath = existsSync(bundledNode) ? bundledNode : process.execPath;

const username = 'tld_bench_offline_9f3k';
const harness = new EngineHarness({
  prefix: 'bench-bridge',
  config: {
    schema: 1,
    username,
    connectorMode: 'live',
    autoReconnect: true,
    logLevel: 'warn',
    updates: {
      autoCheck: false,
      notify: false,
      channel: 'stable',
      manifestBaseUrl: 'https://github.com/kyaux0/tiktok-live-dock',
    },
  },
  env: { TLD_NODE_PATH: runtimePath, TLD_BRIDGE_DIR: path.join(REPO_ROOT, 'engine', 'connector-bridge') },
});

let result = null;
try {
  const t0 = performance.now();
  await harness.start();
  const startupMs = performance.now() - t0;
  const enginePid = harness.child.pid;
  const cmd = await harness.sendCommand('connect', { username, mode: 'live' });
  if (!cmd.ok) throw new Error(`connect failed: ${cmd.error}`);

  // Launch the bridge sampler and engine baseline sample right away.
  const preWall = performance.now();
  const frameStart = harness.frames.length;
  const samplerPromise = sampleBridgeChild(enginePid, Math.max(30000, seconds * 1000 + 10000));
  const enginePre = await psJson(processScript(enginePid));
  // Finish the engine measurement window.
  const remaining = seconds * 1000 - (performance.now() - preWall);
  if (remaining > 0) await sleep(remaining);
  const enginePost = await psJson(processScript(enginePid));
  const rawSamples = await samplerPromise;
  const wallSec = (performance.now() - preWall) / 1000;
  if (rawSamples.length === 0) throw new Error('Node connector bridge was not sampled while alive.');
  const bridgePid = rawSamples[0].pid;

  const tBase = Date.parse(rawSamples[0].tUtc);
  const bridgeSamples = rawSamples.map((s) => ({
    tSec: round((Date.parse(s.tUtc) - tBase) / 1000, 2),
    workingSetMb: mb(s.workingSet),
    privateMb: mb(s.privateBytes),
    peakWorkingSetMb: mb(s.peakWorkingSet),
    cpuSeconds: round(s.cpuSec, 3),
    threads: s.threads,
    handles: s.handles,
  }));
  // A final sample can catch the process during teardown (1 thread, 0 handles,
  // pages already released). Keep those samples in the JSON but compute the
  // "running" figures from samples where the bridge still has its worker pool.
  const runningSamples = bridgeSamples.filter((s) => s.threads > 1 && s.handles > 0);
  const runningLast = runningSamples.length > 0 ? runningSamples[runningSamples.length - 1] : bridgeSamples[bridgeSamples.length - 1];
  const firstOut = bridgeSamples[0];
  const lastOut = bridgeSamples[bridgeSamples.length - 1];
  const maxWs = Math.max(...bridgeSamples.map((s) => s.workingSetMb));
  const maxPriv = Math.max(...bridgeSamples.map((s) => s.privateMb));
  const observedSec = Math.max(0.05, lastOut.tSec - firstOut.tSec);
  const aliveSec = Math.max(0.05, runningLast.tSec - firstOut.tSec);
  const bridgeCpu = runningLast.cpuSeconds - firstOut.cpuSeconds;
  const bridgeCpuPct = (bridgeCpu / aliveSec) * 100;

  const frames = harness.frames.slice(frameStart);
  const connectionFrames = frames.filter((f) => f.type === 'connection').map((f) => ({
    state: f.connection.state,
    retryable: f.connection.retryable,
    attempt: f.connection.attempt,
    errorClass: f.connection.errorClass ?? null,
    error: f.connection.detail ?? f.connection.error ?? null,
  }));
  const lastConn = [...harness.frames].reverse().find((f) => f.type === 'connection')?.connection ?? null;

  // Stop monitoring and confirm the sidecar is gone.
  const stopCmd = await harness.sendCommand('disconnect', {});
  if (!stopCmd.ok) throw new Error(`disconnect failed: ${stopCmd.error}`);
  let bridgeGone = false;
  const exitDeadline = Date.now() + 6000;
  while (Date.now() < exitDeadline) {
    const still = await findBridgePid(enginePid);
    if (!still) { bridgeGone = true; break; }
    await sleep(150);
  }

  const logicalCpus = os.cpus().length;
  const engineCpu = enginePost.cpuSec - enginePre.cpuSec;
  result = {
    benchmark: 'tld-engine + node bridge (live mode, nonexistent user)',
    timestampUtc: new Date().toISOString(),
    seconds: round(wallSec, 2),
    username,
    nodeRuntime: runtimePath,
    startupToSnapshotMs: round(startupMs, 1),
    engine: {
      workingSetMb: mb(enginePost.workingSet),
      privateMb: mb(enginePost.privateBytes),
      peakWorkingSetMb: mb(enginePost.peakWorkingSet),
      cpuSeconds: round(engineCpu, 3),
      cpuPercentOneCore: round((engineCpu / wallSec) * 100, 2),
      readMb: mb(enginePost.readBytes - enginePre.readBytes),
      writeMb: mb(enginePost.writeBytes - enginePre.writeBytes),
    },
    bridge: {
      pid: bridgePid,
      sampledTotalSec: observedSec,
      sampledRunningSec: aliveSec,
      sampleCount: rawSamples.length,
      lastRunningWorkingSetMb: runningLast.workingSetMb,
      lastRunningPrivateMb: runningLast.privateMb,
      maxSampledWorkingSetMb: maxWs,
      maxSampledPrivateMb: maxPriv,
      peakWorkingSetMb: lastOut.peakWorkingSetMb,
      threads: runningLast.threads,
      handles: runningLast.handles,
      cpuSecondsObserved: round(bridgeCpu, 3),
      cpuPercentOneCoreWhileRunning: round(bridgeCpuPct, 2),
      cpuSecondsTotalAtLastRunningSample: runningLast.cpuSeconds,
      teardownSampleObserved: runningLast !== lastOut,
      samples: bridgeSamples,
    },
    combinedAtBridgeLastRunningSample: {
      workingSetMb: round(mb(enginePost.workingSet) + runningLast.workingSetMb, 2),
      privateMb: round(mb(enginePost.privateBytes) + runningLast.privateMb, 2),
      note: 'engine measured over the full window; bridge uses its last running sample (it exits after the permanent lookup failure)',
    },
    bridgeGoneAfterDisconnect: bridgeGone,
    connectionFrames,
    lastConnection: lastConn
      ? {
          state: lastConn.state,
          retryable: lastConn.retryable,
          attempt: lastConn.attempt,
          error: lastConn.detail ?? lastConn.error ?? null,
          errorClass: lastConn.errorClass ?? null,
        }
      : null,
    notes: [
      'Contacts TikTok through the real bridge for a nonexistent user. TikTok answers user_not_found (classified permanent/auth), so the engine closes the bridge after its connect attempt; bridge figures are a short-lived startup/connect footprint, not a steady-state active-LIVE figure.',
      'The engine is sampled over the full window and stays alive after the bridge exits. Node is not running at all in idle or simulator modes.',
      'Bridge runtime: Node.js 22.24.0 + pinned tiktok-live-connector@2.6.0.',
    ],
  };
} catch (err) {
  console.error(`FAIL bridge-bench: ${err.stack || err.message}`);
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
