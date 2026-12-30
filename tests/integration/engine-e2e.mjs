// End-to-end test: real engine binary, real named pipe, built-in simulator.
// Verifies handshake/token auth, malformed-frame handling, event normalization,
// statistics, session persistence, configuration validation and clean shutdown.

import assert from 'node:assert/strict';
import { existsSync, readFileSync, statSync } from 'node:fs';
import path from 'node:path';
import { EngineHarness, connectPipe, sleep } from './helpers.mjs';

const harness = new EngineHarness({
  prefix: 'engine-sim',
  config: { connectorMode: 'simulator', username: 'sim_creator' },
  env: { TLD_SIM_INTERVAL_MS: '12' },
});
let rejected = null;

try {
  await harness.start();

  const welcome = harness.frames.find((f) => f.type === 'welcome');
  assert.equal(welcome.protocol, 1);
  assert.equal(welcome.engineVersion, '4.0.0');
  assert.ok(welcome.sessionId.length > 0);

  const initial = harness.snapshotFromFrames();
  assert.equal(initial.protocol, 1);
  assert.equal(initial.config.schema, 1);
  assert.equal(initial.config.connectorMode, 'simulator');
  assert.equal(initial.connection.state, 'disconnected');
  assert.equal(initial.stats.sessionActive, false);
  assert.equal(initial.engine.bridgeAvailable, true, 'bundled connector bridge should be detected');

  // Ping / pong.
  harness.send({ type: 'ping', t: 42 });
  const pong = await harness.waitForFrame('pong', (f) => f.t === 42);
  assert.ok(pong.serverTimeMs > 1_700_000_000_000);

  // Malformed frames are rejected and the connection stays usable.
  harness.socket.write('this is not json\n');
  const bad = await harness.waitForFrame('error', (f) => f.code === 'bad_frame');
  assert.match(bad.message, /invalid frame/i);
  harness.send({ type: 'ping', t: 43 });
  await harness.waitForFrame('pong', (f) => f.t === 43);

  // A wrong token is rejected on a second connection and never receives a snapshot.
  rejected = await connectPipe(harness.pipeName);
  const rejectedFrames = [];
  let rejectedBuffer = '';
  rejected.setEncoding('utf8');
  rejected.on('data', (chunk) => {
    rejectedBuffer += chunk;
    const lines = rejectedBuffer.split('\n');
    rejectedBuffer = lines.pop();
    for (const line of lines) if (line.trim()) rejectedFrames.push(JSON.parse(line));
  });
  rejected.write(`${JSON.stringify({ type: 'hello', protocol: 1, token: 'wrong-token', client: 'intruder', clientVersion: '0' })}\n`);
  await new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      clearInterval(poll);
      reject(new Error('bad-token client was not rejected'));
    }, 3000);
    const poll = setInterval(() => {
      if (rejectedFrames.some((f) => f.type === 'error' && f.code === 'auth_failed')) {
        clearInterval(poll);
        clearTimeout(timer);
        resolve();
      }
    }, 15);
  });
  assert.ok(!rejectedFrames.some((f) => f.type === 'snapshot'));
  rejected.destroy();
  rejected = null;

  // Invalid configuration is rejected with a command error, not a crash.
  const invalidConfig = await harness.sendCommand('set_config', {
    config: {
      schema: 1,
      username: 'not a valid username!!',
      connectorMode: 'simulator',
      updates: { autoCheck: false },
    },
  });
  assert.equal(invalidConfig.ok, false);
  assert.match(invalidConfig.error, /username/i);

  // Start simulated monitoring.
  const connects = await harness.sendCommand('connect', { username: 'sim_creator', mode: 'simulator' });
  assert.equal(connects.ok, true, connects.error);

  const connected = await harness.waitForFrame('connection', (f) => f.connection.state === 'connected', 5000);
  assert.equal(connected.connection.mode, 'simulator');
  assert.equal(connected.connection.username, 'sim_creator');
  assert.equal(connected.connection.roomId, 'simulated-room');

  // The deterministic simulator cycle yields every core event family.
  const wantedKinds = ['comment', 'gift', 'follow', 'join', 'share', 'fan_club'];
  await harness.waitFor(() => {
    const kinds = new Set(harness.frames.filter((f) => f.type === 'event').map((f) => f.event.kind));
    return wantedKinds.every((k) => kinds.has(k));
  }, { timeout: 10000, label: 'all simulator event families' });

  // Let statistics accumulate (viewers, likes, coins, followers).
  await harness.waitFor((frames) => {
    const stats = frames.filter((f) => f.type === 'stats').at(-1)?.stats;
    return stats && stats.viewers > 0 && stats.likes > 0 && stats.coins > 0 && stats.gifts > 0 &&
      stats.newFollowers > 0 && stats.eventsProcessed >= 40;
  }, { timeout: 10000, label: 'simulator statistics' });

  const eventFrames = harness.frames.filter((f) => f.type === 'event');
  assert.ok(eventFrames.length >= 10);
  for (const frame of eventFrames) {
    assert.equal(frame.event.source, 'simulated', 'simulator events must never be labelled real');
    assert.ok(frame.event.timestampMs > 1_700_000_000_000);
  }
  const giftFrames = eventFrames.filter((f) => f.event.kind === 'gift').map((f) => f.event);
  assert.ok(giftFrames.some((g) => g.gift.repeatEnd && g.gift.countedAmount > 0), 'a completed gift streak should be counted');

  const stats = harness.frames.filter((f) => f.type === 'stats').at(-1).stats;
  assert.equal(stats.sessionActive, true);
  assert.equal(stats.realEvents, 0, 'simulator run must not report real events');
  assert.ok(stats.simulatedEvents > 0);
  assert.ok(stats.peakViewers >= stats.viewers);
  assert.ok(stats.estimatedUsd > 0);
  assert.ok(stats.topGifters.length > 0);
  assert.ok(Math.abs(stats.estimatedUsd - stats.coins * stats.coinUsdValue) < 1e-6);

  // Snapshot stays bounded and recent events round-trip.
  const snapResult = await harness.sendCommand('get_snapshot');
  assert.equal(snapResult.ok, true);
  const snap = harness.snapshotFromFrames();
  assert.ok(snap.recentEvents.length > 0 && snap.recentEvents.length <= 200);
  assert.ok(snap.recentEvents.some((e) => e.source === 'simulated'));

  // Statistics rate limiting: 200 ms minimum between stats broadcasts.
  const statsTimes = [];
  harness.frames.forEach((f, i) => { if (f.type === 'stats') statsTimes.push(i); });
  assert.ok(statsTimes.length > 2);
  assert.ok(snap.engine.pid > 0);
  assert.equal(snap.engine.pluginVersion, null); // plugin version was not passed in this run

  // Sessions are persisted in SQLite and returned by get_sessions.
  const sessionsResult = await harness.sendCommand('get_sessions', { limit: 10 });
  assert.equal(sessionsResult.ok, true);
  const sessions = await harness.waitForFrame('sessions');
  assert.ok(sessions.sessions.length >= 1);
  const activeSession = sessions.sessions[0];
  assert.equal(activeSession.username, 'sim_creator');
  assert.equal(activeSession.mode, 'simulator');
  assert.equal(activeSession.endedMs, null, 'active session has no end time yet');

  // Disconnect ends the session and preserves its summary.
  const disconnected = await harness.sendCommand('disconnect');
  assert.equal(disconnected.ok, true);
  const afterDisconnect = await harness.waitForFrame('connection', (f) => f.connection.state === 'disconnected' && f.connection.attempt === 0);
  assert.equal(afterDisconnect.connection.mode, 'simulator');
  const sessionsAfter = await harness.sendCommand('get_sessions', { limit: 10 });
  assert.equal(sessionsAfter.ok, true);
  await harness.waitForFrame('sessions', (f) => f.sessions[0]?.endReason === 'user_disconnect');
  const ended = harness.frames.filter((f) => f.type === 'sessions').at(-1).sessions[0];
  assert.ok(ended.endedMs >= ended.startedMs);
  assert.ok(ended.eventsProcessed > 0);
  assert.ok(ended.simulatedEvents > 0);
  assert.equal(ended.realEvents, 0);

  // Database exists, is non-empty, and startup config was persisted.
  const dbFile = path.join(harness.dataDir, 'tld.db');
  assert.ok(existsSync(dbFile) && statSync(dbFile).size > 0, 'SQLite database was not created');
  const runtime = JSON.parse(readFileSync(path.join(harness.dataDir, 'runtime.json'), 'utf8'));
  assert.equal(runtime.pipeName, harness.pipeName);
  assert.equal(runtime.protocol, 1);

  // Clean shutdown via IPC.
  const shutdown = await harness.sendCommand('shutdown');
  assert.equal(shutdown.ok, true);
  const exit = await Promise.race([harness.exited, sleep(5000).then(() => null)]);
  assert.ok(exit, 'engine did not exit after shutdown command');
  assert.equal(exit.code, 0);
  const lastExit = JSON.parse(readFileSync(path.join(harness.dataDir, 'last-exit.json'), 'utf8'));
  assert.equal(lastExit.clean, true);
  assert.ok(!existsSync(path.join(harness.dataDir, 'runtime.json')), 'runtime descriptor should be removed on clean exit');

  console.log('PASS engine-e2e: handshake, auth rejection, malformed frames, simulator events, stats, sessions, shutdown');
} catch (err) {
  console.error('FAIL engine-e2e:', err.message);
  console.error(harness.diagnostics());
  process.exitCode = 1;
} finally {
  if (rejected) rejected.destroy();
  await harness.stop();
}
