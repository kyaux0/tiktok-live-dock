// Shared helpers for the end-to-end integration tests.
// These tests use the real compiled tld-engine.exe over the real Windows
// named-pipe IPC transport. Nothing is mocked below the IPC boundary except
// the connector bridge in the reconnect scenario.

import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');

export function findEngineExe() {
  const override = process.env.TLD_ENGINE_EXE;
  if (override && existsSync(override)) return override;
  for (const profile of ['release', 'debug']) {
    const candidate = path.join(REPO_ROOT, 'engine', 'target', profile, 'tld-engine.exe');
    if (existsSync(candidate)) return candidate;
  }
  throw new Error('tld-engine.exe was not found. Run "cargo build --release" in engine/ first.');
}

export function findUpdaterExe() {
  const override = process.env.TLD_UPDATER_EXE;
  if (override && existsSync(override)) return override;
  for (const profile of ['release', 'debug']) {
    const candidate = path.join(REPO_ROOT, 'engine', 'target', profile, 'tld-updater.exe');
    if (existsSync(candidate)) return candidate;
  }
  throw new Error('tld-updater.exe was not found. Run "cargo build --release" in engine/ first.');
}

export function makeTempDir(prefix) {
  return mkdtempSync(path.join(os.tmpdir(), `tld-${prefix}-`));
}

export function safeRemoveDir(dir) {
  try {
    rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
  } catch {
    // Best-effort cleanup of temp data. Leaves nothing in the repository.
  }
}

export function writeTestConfig(dataDir, overrides = {}) {
  mkdirSync(dataDir, { recursive: true });
  const config = {
    schema: 1,
    username: '',
    connectorMode: 'simulator',
    autoReconnect: true,
    logLevel: 'warn',
    updates: {
      autoCheck: false,
      notify: false,
      channel: 'stable',
      manifestBaseUrl: 'https://github.com/kyaux0/tiktok-live-dock',
    },
    ...overrides,
  };
  writeFileSync(path.join(dataDir, 'config.json'), JSON.stringify(config, null, 2));
}

export function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

export async function waitFor(predicate, { timeout = 10000, interval = 15, label = 'condition' } = {}) {
  const deadline = Date.now() + timeout;
  for (;;) {
    const value = await predicate();
    if (value) return value;
    if (Date.now() > deadline) throw new Error(`Timed out after ${timeout} ms waiting for ${label}`);
    await sleep(interval);
  }
}

export function connectPipe(pipeName) {
  if (process.platform !== 'win32') {
    return Promise.reject(new Error('This test targets the Windows named-pipe transport.'));
  }
  return new Promise((resolve, reject) => {
    const socket = net.createConnection(`\\\\.\\pipe\\${pipeName}`);
    const timer = setTimeout(() => {
      socket.destroy();
      reject(new Error(`Timed out connecting to pipe ${pipeName}`));
    }, 1500);
    socket.once('connect', () => {
      clearTimeout(timer);
      resolve(socket);
    });
    socket.once('error', (err) => {
      clearTimeout(timer);
      reject(err);
    });
  });
}

export class EngineHarness {
  constructor({ engineExe = findEngineExe(), prefix = 'engine', config = {}, extraArgs = [], env = {} } = {}) {
    this.engineExe = engineExe;
    this.tempRoot = makeTempDir(prefix);
    this.dataDir = path.join(this.tempRoot, 'data');
    this.pipeName = `tld-e2e-${process.pid}-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
    this.frames = [];
    this.buffer = '';
    this.stderr = '';
    this.stdout = '';
    this.child = null;
    this.socket = null;
    this.nextId = 0;
    this.extraArgs = extraArgs;
    this.env = {
      TLD_BRIDGE_DIR: path.join(REPO_ROOT, 'engine', 'connector-bridge'),
      TLD_NODE_PATH: process.execPath,
      ...env,
    };
    this.exited = null;
    writeTestConfig(this.dataDir, config);
  }

  async start() {
    const args = [
      '--data-dir', this.dataDir,
      '--pipe', this.pipeName,
      '--stay-alive',
      '--grace-ms', '400',
      ...this.extraArgs,
    ];
    this.child = spawn(this.engineExe, args, {
      cwd: path.dirname(this.engineExe),
      env: { ...process.env, ...this.env },
      stdio: ['ignore', 'pipe', 'pipe'],
      windowsHide: true,
    });
    this.child.stdout.on('data', (d) => { this.stdout += d.toString(); });
    this.child.stderr.on('data', (d) => { this.stderr += d.toString(); });
    this.exited = new Promise((resolve) => {
      this.child.once('exit', (code, signal) => resolve({ code, signal }));
    });
    await waitFor(() => existsSync(path.join(this.dataDir, 'engine.token')), {
      timeout: 8000,
      label: 'engine token file',
    });
    this.token = readFileSync(path.join(this.dataDir, 'engine.token'), 'utf8').trim();
    if (!this.token || this.token.length < 32) throw new Error('Engine token is missing or too short.');

    // The pipe may exist a moment before connect succeeds; retry briefly.
    await waitFor(async () => {
      try {
        this.socket = await connectPipe(this.pipeName);
        return true;
      } catch {
        return false;
      }
    }, { timeout: 5000, interval: 40, label: 'named pipe listener' });
    this.socket.setEncoding('utf8');
    this.socket.on('data', (chunk) => this.#onData(chunk));
    this.socket.on('error', () => {});
    this.send({
      type: 'hello',
      protocol: 1,
      token: this.token,
      client: 'integration-test',
      clientVersion: '4.0.0',
      obsVersion: '32.2.2',
    });
    await this.waitForFrame('welcome', undefined, 5000);
    await this.waitForFrame('snapshot', undefined, 5000);
  }

  #onData(chunk) {
    this.buffer += chunk;
    for (;;) {
      const index = this.buffer.indexOf('\n');
      if (index < 0) break;
      const line = this.buffer.slice(0, index).trim();
      this.buffer = this.buffer.slice(index + 1);
      if (!line) continue;
      try {
        const frame = JSON.parse(line);
        // Non-enumerable arrival time for latency measurements in benchmarks.
        Object.defineProperty(frame, 'receivedAtMs', { value: Date.now(), enumerable: false });
        this.frames.push(frame);
      } catch {
        this.frames.push({ type: '<invalid-json>', raw: line });
      }
    }
  }

  send(obj) {
    this.socket.write(`${JSON.stringify(obj)}\n`);
  }

  async sendCommand(name, args = {}, timeout = 5000) {
    const id = `t${++this.nextId}`;
    this.send({ type: 'command', id, name, args });
    return this.waitForFrame('command_result', (f) => f.id === id, timeout);
  }

  async waitForFrame(type, predicate = undefined, timeout = 8000) {
    return waitFor(() => this.frames.find((f) => f.type === type && (!predicate || predicate(f))), {
      timeout,
      label: `frame type=${type}`,
    });
  }

  async waitFor(predicate, opts = {}) {
    return waitFor(() => predicate(this.frames, this), opts);
  }

  snapshotFromFrames() {
    const snapshots = this.frames.filter((f) => f.type === 'snapshot');
    return snapshots.length ? snapshots[snapshots.length - 1].snapshot : null;
  }

  async closeSocket() {
    if (this.socket && !this.socket.destroyed) {
      this.socket.destroy();
    }
    this.socket = null;
  }

  async stop() {
    await this.closeSocket();
    if (this.child && this.child.exitCode === null) {
      try { this.child.kill(); } catch { /* ignore */ }
      await Promise.race([this.exited, sleep(1500)]);
    }
    safeRemoveDir(this.tempRoot);
  }

  diagnostics() {
    return `\n--- engine stderr ---\n${this.stderr.slice(-3000)}\n--- frames (last 8) ---\n${this.frames.slice(-8).map((f) => JSON.stringify(f)).join('\n')}`;
  }
}
