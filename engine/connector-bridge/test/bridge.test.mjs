import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import readline from 'node:readline';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const bridgePath = path.join(here, '..', 'bridge.mjs');
const mockUrl = pathToFileURL(path.join(here, 'mock-connector.mjs')).href;

// Import pure helpers without starting the stdin loop.
process.env.TLD_BRIDGE_NO_AUTOSTART = '1';
const bridge = await import(pathToFileURL(bridgePath).href);

function startBridge(extraEnv = {}) {
  const child = spawn(process.execPath, [bridgePath], {
    stdio: ['pipe', 'pipe', 'pipe'],
    env: {
      ...process.env,
      TLD_BRIDGE_CONNECTOR_MODULE: mockUrl,
      TLD_BRIDGE_NO_AUTOSTART: '0',
      ...extraEnv,
    },
    windowsHide: true,
  });
  const frames = [];
  const waiters = [];
  let stderr = '';
  child.stderr.on('data', (d) => {
    stderr += d.toString();
  });
  const rl = readline.createInterface({ input: child.stdout });
  rl.on('line', (line) => {
    let frame;
    try {
      frame = JSON.parse(line);
    } catch {
      frame = { type: '__non_json__', line };
    }
    frames.push(frame);
    for (const waiter of [...waiters]) {
      if (waiter.pred(frame)) {
        waiters.splice(waiters.indexOf(waiter), 1);
        waiter.resolve(frame);
      }
    }
  });
  const send = (obj) => child.stdin.write(`${typeof obj === 'string' ? obj : JSON.stringify(obj)}\n`);
  const waitFor = (pred, timeoutMs = 6000) => {
    const existing = frames.find(pred);
    if (existing) return Promise.resolve(existing);
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        reject(new Error(`timed out waiting for frame. frames=${JSON.stringify(frames)} stderr=${stderr}`));
      }, timeoutMs);
      waiters.push({
        pred,
        resolve: (frame) => {
          clearTimeout(timer);
          resolve(frame);
        },
      });
    });
  };
  const exit = () =>
    new Promise((resolve) => {
      if (child.exitCode !== null) resolve(child.exitCode);
      else child.once('exit', (code) => resolve(code));
    });
  return { child, frames, send, waitFor, exit, stderr: () => stderr };
}

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// ---------------------------------------------------------------------------
// Pure flattening helpers
// ---------------------------------------------------------------------------

test('flattenChat maps content, user and common fields', () => {
  const event = bridge.flattenChat({
    common: { msgId: '123', createTime: '1766000000000' },
    user: { id: '42', displayId: 'alice', nickname: 'Alice' },
    content: 'hi there',
  });
  assert.deepEqual(event, {
    type: 'chat',
    msgId: '123',
    createTime: 1766000000000,
    user: { id: '42', uniqueId: 'alice', nickname: 'Alice' },
    comment: 'hi there',
  });
});

test('flattenGift distinguishes streak updates from the streak end', () => {
  const base = {
    common: { msgId: 'g1', createTime: '1766000000000' },
    user: { id: '7', displayId: 'bob', nickname: 'Bob' },
    giftId: '5655',
    repeatCount: 3,
    gift: { name: 'Rose', diamondCount: 1, type: 1 },
  };
  const mid = bridge.flattenGift({ ...base, repeatEnd: 0 });
  assert.equal(mid.repeatCount, 3);
  assert.equal(mid.diamondCount, 1);
  assert.equal(mid.giftType, 1);
  assert.equal(mid.repeatEnd, false);

  const end = bridge.flattenGift({ ...base, repeatEnd: 1 });
  assert.equal(end.repeatEnd, true);

  const nonStreak = bridge.flattenGift({
    ...base,
    giftId: '999',
    repeatEnd: 0,
    gift: { name: 'Car', diamondCount: 500, type: 0 },
  });
  assert.equal(nonStreak.giftType, 0);
  assert.equal(nonStreak.diamondCount, 500);
});

test('flattenLike keeps count and total strings numeric', () => {
  const event = bridge.flattenLike({ user: { id: '1' }, count: 5, total: '12345' });
  assert.equal(event.likeCount, 5);
  assert.equal(event.totalLikeCount, 12345);
  assert.equal(event.type, 'like');
});

test('flattenMember never invents a viewer count', () => {
  const event = bridge.flattenMember({
    common: { msgId: 'm1' },
    user: { id: '1', displayId: 'u' },
    memberCount: 88,
  });
  assert.equal(event.type, 'member');
  assert.equal('viewerCount' in event, false);
});

test('flattenRoomUser uses total as viewers and ignores cumulative totalUser', () => {
  const event = bridge.flattenRoomUser({ total: '88', totalUser: '9999', common: { createTime: '1766000000000' } });
  assert.equal(event.type, 'roomUser');
  assert.equal(event.viewerCount, 88);
  assert.equal(bridge.flattenRoomUser({ totalUser: '9999' }), null);
});

test('flattenSocial and flattenBarrage produce follow, share and fanclub events', () => {
  const follow = bridge.flattenSocial('follow', { common: { msgId: 'f1' }, user: { id: '9', displayId: 'e' } });
  assert.equal(follow.type, 'follow');
  assert.equal(follow.msgId, 'f1');
  const share = bridge.flattenSocial('share', { common: { msgId: 's1' }, user: { id: '9' } });
  assert.equal(share.type, 'share');
  const fan = bridge.flattenBarrage('superFanJoin', { common: { msgId: 'b1' }, user: { id: '9' } });
  assert.equal(fan.type, 'fanclub');
  assert.equal(fan.subtype, 'superFanJoin');
});

test('flattenRoomInfo reads followers and likes from the room info payload', () => {
  const event = bridge.flattenRoomInfo({
    data: {
      owner: { id: '42', follow_info: { follower_count: 12345 } },
      stats: { like_count: 6789, total_user: 999 },
    },
  });
  assert.deepEqual(
    { type: event.type, followerCount: event.followerCount, likeCount: event.likeCount },
    { type: 'roomInfo', followerCount: 12345, likeCount: 6789 },
  );
  assert.equal('viewerCount' in event, false);
  assert.equal(bridge.flattenRoomInfo({ data: { owner: {} } }), null);
});

test('classifyError maps connector error classes', () => {
  const named = (name, message, extra = {}) => Object.assign(Object.create(Error.prototype), { name, constructor: { name }, message, ...extra });
  assert.equal(bridge.classifyError(named('ConnectCancelledError', 'cancelled')), null);
  assert.equal(bridge.classifyError(named('UserOfflineError', 'offline')).class, 'offline');
  assert.equal(bridge.classifyError(named('InvalidUniqueIdError', 'bad')).class, 'user_not_found');
  assert.equal(bridge.classifyError(named('SignatureRateLimitError', 'slow down')).class, 'rate_limited');
  assert.equal(bridge.classifyError(named('PremiumFeatureError', 'premium')).class, 'auth');
  assert.equal(bridge.classifyError(named('SignatureMissingTokensError', 'missing')).class, 'auth');
  assert.equal(bridge.classifyError(named('ConnectTimeoutError', 'timeout')).class, 'network');
  assert.equal(bridge.classifyError(named('SchemaDecodeError', 'bad frame')).class, 'protocol');
  const composite = bridge.classifyError(
    named('InvalidResponseCompositeError', 'Euler Stream responded with HTTP 401: requires a Business plan (API key)'),
  );
  assert.equal(composite.class, 'auth');
  assert.equal(bridge.classifyError(named('Error', 'getaddrinfo ENOTFOUND tiktok.com')).class, 'network');
  const unknown = bridge.classifyError(named('Error', 'something odd'));
  assert.equal(unknown.class, 'unknown');
  assert.equal(unknown.retryable, true);
});

// ---------------------------------------------------------------------------
// End-to-end over stdin/stdout with the mock connector module
// ---------------------------------------------------------------------------

test('bridge streams status, roomInfo and flattened events over stdout', async () => {
  const b = startBridge();
  try {
    b.send({ type: 'connect', username: '@MockUser', apiKey: 'super-secret-test-key-12345' });
    const connected = await b.waitFor((f) => f.type === 'status' && f.state === 'connected');
    assert.equal(connected.roomId, '7000000000000000001');

    const chat = await b.waitFor((f) => f.type === 'event' && f.event.type === 'chat');
    assert.equal(chat.event.comment, 'hello from mock');
    assert.equal(chat.event.user.uniqueId, 'alice');

    const roomInfo = await b.waitFor((f) => f.type === 'event' && f.event.type === 'roomInfo');
    assert.equal(roomInfo.event.followerCount, 12345);
    assert.equal(roomInfo.event.likeCount, 6789);

    const roomUser = await b.waitFor((f) => f.type === 'event' && f.event.type === 'roomUser');
    assert.equal(roomUser.event.viewerCount, 88);

    const member = await b.waitFor((f) => f.type === 'event' && f.event.type === 'member');
    assert.equal('viewerCount' in member.event, false);

    for (const type of ['gift', 'like', 'follow', 'share']) {
      await b.waitFor((f) => f.type === 'event' && f.event.type === type);
    }
    const fan = await b.waitFor((f) => f.type === 'event' && f.event.type === 'fanclub');
    assert.equal(fan.event.subtype, 'superFanJoin');

    const gifts = b.frames.filter((f) => f.type === 'event' && f.event.type === 'gift');
    assert.equal(gifts.length, 2);
    assert.equal(gifts[0].event.repeatEnd, false);
    assert.equal(gifts[1].event.repeatEnd, true);

    // Protocol purity: every stdout line was JSON, and the API key never leaks.
    assert.equal(b.frames.filter((f) => f.type === '__non_json__').length, 0);
    const wire = JSON.stringify(b.frames);
    assert.equal(wire.includes('super-secret-test-key-12345'), false);
    assert.equal(b.stderr().includes('super-secret-test-key-12345'), false);

    b.send({ type: 'shutdown' });
    assert.equal(await b.exit(), 0);
  } finally {
    b.child.kill();
  }
});

test('offline, invalid, rate limited and auth failures produce classified error frames', async () => {
  const cases = [
    ['offlineuser', 'offline', 'user_offline', false],
    ['badnameuser', 'user_not_found', 'invalid_username', false],
    ['ratelimituser', 'rate_limited', 'rate_limited', true],
    ['authplanuser', 'auth', 'sign_auth', false],
    ['flakyuser', 'network', 'connect_timeout', true],
  ];
  for (const [username, cls, code, retryable] of cases) {
    const b = startBridge();
    try {
      b.send({ type: 'connect', username });
      const err = await b.waitFor((f) => f.type === 'error');
      assert.equal(err.class, cls, `class for ${username}`);
      assert.equal(err.code, code, `code for ${username}`);
      assert.equal(err.retryable, retryable, `retryable for ${username}`);
      assert.equal(typeof err.message, 'string');
      assert.ok(err.message.length > 0);
      // The bridge stays alive for further commands until stdin closes.
      b.send({ type: 'shutdown' });
      assert.equal(await b.exit(), 0);
    } finally {
      b.child.kill();
    }
  }
});

test('stream end is reported as a status, not as a connection error', async () => {
  const b = startBridge();
  try {
    b.send({ type: 'connect', username: 'streamenduser' });
    await b.waitFor((f) => f.type === 'status' && f.state === 'connected');
    await b.waitFor((f) => f.type === 'status' && f.state === 'stream_end');
    await wait(120);
    assert.equal(b.frames.some((f) => f.type === 'error'), false);
    b.send({ type: 'shutdown' });
    assert.equal(await b.exit(), 0);
  } finally {
    b.child.kill();
  }
});

test('unexpected websocket close becomes a retryable network error', async () => {
  const b = startBridge();
  try {
    b.send({ type: 'connect', username: 'dropuser' });
    const err = await b.waitFor((f) => f.type === 'error');
    assert.equal(err.class, 'network');
    assert.equal(err.code, 'websocket_closed');
    assert.equal(err.retryable, true);
    b.send({ type: 'shutdown' });
    assert.equal(await b.exit(), 0);
  } finally {
    b.child.kill();
  }
});

test('malformed stdin lines are ignored and the bridge keeps working', async () => {
  const b = startBridge();
  try {
    b.send('this is not json');
    b.send('{"type":"mystery"}');
    b.send({ type: 'connect', username: 'offlinecheck' });
    const err = await b.waitFor((f) => f.type === 'error');
    assert.equal(err.class, 'offline');
    b.send({ type: 'shutdown' });
    assert.equal(await b.exit(), 0);
  } finally {
    b.child.kill();
  }
});

test('closing stdin makes the bridge exit on its own', async () => {
  const b = startBridge();
  try {
    b.send({ type: 'connect', username: 'janedoe' });
    await b.waitFor((f) => f.type === 'status' && f.state === 'connected');
    b.child.stdin.end();
    const code = await Promise.race([b.exit(), wait(7000).then(() => 'timeout')]);
    assert.equal(code, 0);
  } finally {
    b.child.kill();
  }
});

test('a missing connector module reports a configuration error and exits 2', async () => {
  const b = startBridge({ TLD_BRIDGE_CONNECTOR_MODULE: 'file:///definitely/not/installed/module.mjs' });
  try {
    const err = await b.waitFor((f) => f.type === 'error');
    assert.equal(err.class, 'configuration');
    assert.equal(err.code, 'connector_missing');
    assert.equal(err.retryable, false);
    assert.equal(await b.exit(), 2);
  } finally {
    b.child.kill();
  }
});
