// End-to-end reconnect test using a fake connector bridge.
// Attempt 1 reports a retryable network failure; the engine must enter
// "reconnecting", wait for backoff, spawn a fresh bridge, then connect and
// process a real-marked event from attempt 2.

import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { EngineHarness, safeRemoveDir } from './helpers.mjs';

const fakeBridgeRoot = mkdtempSync(path.join(os.tmpdir(), 'tld-fake-bridge-'));
const fakeBridgeDir = path.join(fakeBridgeRoot, 'bridge');
mkdirSync(fakeBridgeDir, { recursive: true });
writeFileSync(path.join(fakeBridgeDir, 'bridge.mjs'), `
import readline from 'node:readline';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const here = path.dirname(fileURLToPath(import.meta.url));
const countFile = path.join(here, 'attempts.txt');
const send = (obj) => process.stdout.write(JSON.stringify(obj) + '\\n');
const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });
rl.on('line', (line) => {
  let cmd;
  try { cmd = JSON.parse(line); } catch { return; }
  if (cmd.type === 'connect') {
    let count = fs.existsSync(countFile) ? Number(fs.readFileSync(countFile, 'utf8')) : 0;
    count += 1;
    fs.writeFileSync(countFile, String(count));
    send({ type: 'status', state: 'connecting' });
    if (count === 1) {
      setTimeout(() => send({
        type: 'error', class: 'network', code: 'network', retryable: true,
        message: 'simulated network interruption',
      }), 40);
    } else {
      setTimeout(() => {
        send({ type: 'status', state: 'connected', roomId: 'mock-room-2' });
        send({ type: 'event', event: {
          type: 'chat', msgId: 'mock-reconnect-msg-1', createTime: Date.now(),
          user: { id: 'u-9', uniqueId: 'tester', nickname: 'Tester' },
          comment: 'bridge reconnected successfully',
        }});
      }, 40);
    }
  } else if (cmd.type === 'shutdown' || cmd.type === 'disconnect') {
    process.exit(0);
  }
});
process.stdin.on('close', () => process.exit(0));
`);

const run = new EngineHarness({
  prefix: 'engine-reconnect',
  config: { connectorMode: 'live', username: 'reconnect_target', autoReconnect: true },
  env: {
    TLD_BRIDGE_DIR: fakeBridgeDir,
    TLD_NODE_PATH: process.execPath,
  },
});

let failed = false;
try {
  await run.start();
  const connectResult = await run.sendCommand('connect', { username: 'reconnect_target', mode: 'live' });
  assert.equal(connectResult.ok, true, connectResult.error);

  const reconnecting = await run.waitForFrame('connection', (f) => f.connection.state === 'reconnecting', 5000);
  assert.equal(reconnecting.connection.attempt, 1);
  assert.equal(reconnecting.connection.errorClass, 'network');
  assert.equal(reconnecting.connection.retryable, true);
  assert.match(reconnecting.connection.detail, /simulated network interruption/);
  const nextRetry = reconnecting.connection.nextRetryMs;
  assert.ok(nextRetry - Date.now() > 500, 'backoff should delay the retry');
  assert.ok(nextRetry - Date.now() <= 5000, 'first retry should be within a few seconds');

  const connected = await run.waitForFrame('connection', (f) => f.connection.state === 'connected', 9000);
  assert.equal(connected.connection.attempt, 0, 'attempt counter resets after a successful connect');
  assert.equal(connected.connection.roomId, 'mock-room-2');
  assert.equal(connected.connection.errorClass, undefined);

  const ev = await run.waitForFrame('event', (f) => f.event.kind === 'comment', 5000);
  assert.equal(ev.event.text, 'bridge reconnected successfully');
  assert.equal(ev.event.source, 'real', 'events from the live bridge must be marked real');
  assert.equal(ev.event.id, 'm:comment:mock-reconnect-msg-1');

  assert.equal(Number(readFileSync(path.join(fakeBridgeDir, 'attempts.txt'), 'utf8')), 2);

  const stopResult = await run.sendCommand('disconnect');
  assert.equal(stopResult.ok, true);
  await run.waitFor((frames) => frames.some((f) => f.type === 'notice' && /Stopped monitoring/.test(f.message)), {
    timeout: 3000,
    label: 'disconnect notice',
  });

  console.log('PASS engine-reconnect-e2e: retryable failure -> backoff -> new bridge -> connected -> real event');
} catch (err) {
  failed = true;
  console.error('FAIL engine-reconnect-e2e:', err.message);
  console.error(run.diagnostics());
} finally {
  await run.stop();
  safeRemoveDir(fakeBridgeRoot);
}
process.exitCode = failed ? 1 : 0;
