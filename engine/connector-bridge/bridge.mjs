// TikTok LIVE Dock v4 — connector bridge (isolated Node.js sidecar).
//
// The Rust engine starts one bridge process per connection attempt and talks
// to it over stdin/stdout using newline-delimited JSON:
//
//   stdin  (engine -> bridge): {"type":"connect","username":"...","apiKey"?: "..."}
//                              {"type":"disconnect"}
//                              {"type":"shutdown"}
//   stdout (bridge -> engine): {"type":"status","state":"connecting"|"connected"|"stream_end",...}
//                              {"type":"event","event":{...flattened...}}
//                              {"type":"error","message":"...","class":"...","code":"...","retryable":bool}
//
// stdout is reserved for protocol frames. All diagnostics go to stderr and
// are redacted: API keys are never written to any stream.
//
// Real TikTok connectivity is provided by `tiktok-live-connector` (AGPL-3.0-only
// since 2.4.1). It runs here in a separate process and is not linked into the
// plugin or engine; see docs/LICENSING.md. Test suites may point
// TLD_BRIDGE_CONNECTOR_MODULE at a mock module implementing the same small
// surface (TikTokLiveConnection, connect, disconnect, on, roomId, roomInfo).

import readline from 'node:readline';

const CONNECTOR_MODULE = process.env.TLD_BRIDGE_CONNECTOR_MODULE || 'tiktok-live-connector';
const DISCONNECT_TIMEOUT_MS = 4000;

/** @type {any} */
let lib = null;
/** @type {Session | null} */
let active = null;
let shuttingDown = false;
let exitScheduled = false;

const secrets = new Set();

function rememberSecret(value) {
  if (typeof value === 'string' && value.length >= 4) secrets.add(value);
}

function redact(text) {
  let out = String(text ?? '');
  for (const secret of secrets) {
    if (secret && out.includes(secret)) out = out.split(secret).join('[redacted]');
  }
  // Never echo anything that looks like a bearer/API key token from a URL.
  out = out.replace(/([?&](?:api[_-]?key|key|token)=)[^&\s"']+/gi, '$1[redacted]');
  return out;
}

function log(...args) {
  try {
    process.stderr.write(`[bridge] ${args.map((a) => redact(typeof a === 'string' ? a : safeStringify(a))).join(' ')}\n`);
  } catch {
    /* stderr closed: ignore */
  }
}

function safeStringify(value) {
  try {
    return JSON.stringify(value);
  } catch {
    return String(value);
  }
}

function send(frame) {
  if (shuttingDown && frame.type !== 'error') return;
  try {
    process.stdout.write(`${JSON.stringify(frame)}\n`);
  } catch (err) {
    log('stdout write failed', err?.message || err);
  }
}

function sendStatus(session, state, extra = {}) {
  if (session && active !== session) return;
  const frame = { type: 'status', state };
  if (extra.roomId !== undefined && extra.roomId !== null && String(extra.roomId) !== '') {
    frame.roomId = String(extra.roomId);
  }
  if (extra.detail) frame.detail = String(extra.detail);
  send(frame);
}

function sendError(session, info) {
  if (session) {
    if (active !== session || session.closing || session.errorSent) return;
    session.errorSent = true;
  }
  send({
    type: 'error',
    message: redact(info.message).slice(0, 900),
    code: info.code || 'connector_error',
    class: info.class || 'unknown',
    retryable: Boolean(info.retryable),
  });
}

// ---------------------------------------------------------------------------
// Value coercion helpers
// ---------------------------------------------------------------------------

function toCount(value) {
  if (typeof value === 'number') {
    return Number.isFinite(value) && value >= 0 ? Math.trunc(value) : undefined;
  }
  if (typeof value === 'bigint') {
    return value >= 0n && value <= BigInt(Number.MAX_SAFE_INTEGER) ? Number(value) : undefined;
  }
  if (typeof value === 'string') {
    const trimmed = value.trim();
    if (/^\d{1,16}$/.test(trimmed)) {
      const n = Number(trimmed);
      if (Number.isSafeInteger(n)) return n;
    }
  }
  return undefined;
}

function toStringId(value) {
  if (value === undefined || value === null) return undefined;
  if (typeof value === 'string') return value.length ? value : undefined;
  if (typeof value === 'bigint') return value.toString();
  if (typeof value === 'number' && Number.isFinite(value)) return String(value);
  return undefined;
}

function compact(obj) {
  const out = {};
  for (const [key, value] of Object.entries(obj)) {
    if (value !== undefined && value !== null) out[key] = value;
  }
  return out;
}

function mapUser(user) {
  if (!user || typeof user !== 'object') return undefined;
  const mapped = compact({
    id: toStringId(user.idStr ?? user.id ?? user.userId ?? user.user_id),
    uniqueId:
      (typeof user.displayId === 'string' && user.displayId) ||
      (typeof user.uniqueId === 'string' && user.uniqueId) ||
      (typeof user.unique_id === 'string' && user.unique_id) ||
      undefined,
    nickname: typeof user.nickname === 'string' && user.nickname ? user.nickname : undefined,
  });
  return Object.keys(mapped).length ? mapped : undefined;
}

function eventEnvelope(data, type) {
  const common = data && typeof data === 'object' && data.common && typeof data.common === 'object' ? data.common : {};
  const createTime = toCount(common.createTime) ?? Date.now();
  return compact({
    type,
    msgId: toStringId(common.msgId),
    createTime,
    user: mapUser(data?.user),
  });
}

// ---------------------------------------------------------------------------
// Flattening raw connector payloads into the bridge event protocol
// (consumed by `normalize_bridge_event` in engine/crates/tld-engine/src/event.rs)
// ---------------------------------------------------------------------------

export function flattenChat(data) {
  return compact({
    ...eventEnvelope(data, 'chat'),
    comment: typeof data?.content === 'string' ? data.content : undefined,
  });
}

export function flattenGift(data) {
  const gift = data?.gift && typeof data.gift === 'object' ? data.gift : undefined;
  const extended = data?.extendedGiftInfo && typeof data.extendedGiftInfo === 'object' ? data.extendedGiftInfo : undefined;
  const repeatCount = toCount(data?.repeatCount);
  const giftType = toCount(gift?.type ?? extended?.giftType ?? extended?.type);
  // Protobuf encodes repeatEnd as 0/1; tolerate booleans from mocks/newer APIs.
  const repeatEnd = data?.repeatEnd === 1 || data?.repeatEnd === true;
  return compact({
    ...eventEnvelope(data, 'gift'),
    giftId: toStringId(data?.giftId ?? gift?.id ?? extended?.id),
    giftName: (typeof gift?.name === 'string' && gift.name) || (typeof extended?.name === 'string' && extended.name) || undefined,
    repeatCount: repeatCount === undefined ? 1 : repeatCount,
    diamondCount: toCount(gift?.diamondCount ?? extended?.diamondCount) ?? 0,
    giftType: giftType === undefined ? 0 : giftType,
    repeatEnd,
  });
}

export function flattenLike(data) {
  return compact({
    ...eventEnvelope(data, 'like'),
    likeCount: toCount(data?.count) ?? 0,
    totalLikeCount: toCount(data?.total),
  });
}

export function flattenMember(data) {
  // NOTE: `memberCount` is a join counter, not an exact viewer count, so it is
  // deliberately not mapped to `viewerCount`. Viewer counts come from ROOM_USER.
  return eventEnvelope(data, 'member');
}

export function flattenRoomUser(data) {
  // `total` is the current viewer count; `totalUser` is the cumulative
  // audience and must not be substituted for it.
  const viewers = toCount(data?.total);
  if (viewers === undefined) return null;
  const common = data?.common && typeof data.common === 'object' ? data.common : {};
  return compact({
    type: 'roomUser',
    createTime: toCount(common.createTime) ?? Date.now(),
    viewerCount: viewers,
  });
}

export function flattenSocial(kind, data) {
  return eventEnvelope(data, kind);
}

export function flattenBarrage(subtype, data) {
  return compact({
    ...eventEnvelope(data, 'fanclub'),
    subtype,
  });
}

export function flattenRoomInfo(rawRoomInfo) {
  const data = rawRoomInfo && typeof rawRoomInfo === 'object' && rawRoomInfo.data ? rawRoomInfo.data : rawRoomInfo;
  if (!data || typeof data !== 'object') return null;
  const owner = data.owner && typeof data.owner === 'object' ? data.owner : {};
  const follow = owner.follow_info ?? owner.followInfo ?? owner.follow_info_info ?? {};
  const stats = data.stats && typeof data.stats === 'object' ? data.stats : {};
  const followerCount = toCount(follow.follower_count ?? follow.followerCount ?? owner.follower_count ?? owner.followerCount);
  const likeCount = toCount(stats.like_count ?? stats.likeCount ?? data.like_count ?? data.likeCount);
  if (followerCount === undefined && likeCount === undefined) return null;
  return compact({
    type: 'roomInfo',
    createTime: Date.now(),
    followerCount,
    likeCount,
  });
}

// ---------------------------------------------------------------------------
// Error classification
// ---------------------------------------------------------------------------

export function classifyError(err) {
  const name = err?.constructor?.name || err?.name || 'Error';
  const rawMessage =
    typeof err?.message === 'string' && err.message.trim().length
      ? err.message
      : typeof err === 'string'
        ? err
        : 'Unknown connector error';
  const message = redact(rawMessage).slice(0, 900);
  const lower = `${name} ${message}`.toLowerCase();

  if (name === 'ConnectCancelledError') return null;
  if (name === 'UserOfflineError') {
    return { class: 'offline', code: 'user_offline', retryable: false, message };
  }
  if (name === 'InvalidUniqueIdError') {
    return { class: 'user_not_found', code: 'invalid_username', retryable: false, message };
  }
  if (name === 'SignatureRateLimitError') {
    return { class: 'rate_limited', code: 'rate_limited', retryable: true, message };
  }
  if (name === 'PremiumFeatureError') {
    return { class: 'auth', code: 'premium_feature', retryable: false, message };
  }
  if (name === 'SignatureMissingTokensError') {
    return { class: 'auth', code: 'missing_tokens', retryable: false, message };
  }
  if (name === 'AuthenticatedWebSocketConnectionError') {
    return { class: 'auth', code: 'authenticated_ws', retryable: false, message };
  }
  if (name === 'ConnectTimeoutError') {
    return { class: 'network', code: 'connect_timeout', retryable: true, message };
  }
  if (name === 'SchemaDecodeError' || name === 'InvalidSchemaNameError') {
    return { class: 'protocol', code: 'schema_decode', retryable: false, message };
  }
  if (name === 'AlreadyConnectedError' || name === 'AlreadyConnectingError') {
    return { class: 'protocol', code: 'already_connected', retryable: false, message };
  }
  if (name === 'SignAPIError') {
    const reason = String(err?.reason ?? '').toLowerCase();
    if (reason.includes('rate limited')) {
      return { class: 'rate_limited', code: 'rate_limited', retryable: true, message };
    }
    if (reason.includes('premium') || reason.includes('sign error') || reason.includes('cookies') || reason.includes('authenticated')) {
      return { class: 'auth', code: 'sign_error', retryable: false, message };
    }
    return { class: 'network', code: 'sign_server', retryable: true, message };
  }

  // Message-based fallbacks (also cover SignAPIError/InvalidResponseCompositeError
  // raised by Euler Stream 401 "Business plan" responses and fetch failures).
  if (/business plan|api[ _-]?key|sign_api_key|unauthorized|forbidden|\b401\b|\b403\b|premium feature|missing token/.test(lower)) {
    return { class: 'auth', code: 'sign_auth', retryable: false, message };
  }
  if (/rate[ _-]?limit|too many requests|\b429\b|retry later/.test(lower)) {
    return { class: 'rate_limited', code: 'rate_limited', retryable: true, message };
  }
  if (/isn't online|is not online|not live|is offline|useroffline|user_offline/.test(lower)) {
    return { class: 'offline', code: 'user_offline', retryable: false, message };
  }
  if (/user not found|unknown user|invalid.*(unique|username)|invaliduniqueid/.test(lower)) {
    return { class: 'user_not_found', code: 'invalid_username', retryable: false, message };
  }
  if (/schemadecode|schema|protocol|decode|empty payload|empty cookies/.test(lower)) {
    return { class: 'protocol', code: 'protocol', retryable: false, message };
  }
  if (/timeout|timed out|econn|enotfound|eai_again|etimedout|econnreset|socket|network|fetch failed|connect error|connecttimeout|dns|\b50[234]\b/.test(lower)) {
    return { class: 'network', code: 'network', retryable: true, message };
  }
  return { class: 'unknown', code: 'connector_error', retryable: true, message };
}

// ---------------------------------------------------------------------------
// Connection session
// ---------------------------------------------------------------------------

class Session {
  constructor(connection, username) {
    this.connection = connection;
    this.username = username;
    this.closing = false;
    this.connected = false;
    this.ended = false;
    this.errorSent = false;
  }
}

function emitEvent(session, event) {
  if (!event || active !== session || session.closing || session.ended) return;
  send({ type: 'event', event });
}

function attachHandlers(session) {
  const conn = session.connection;
  const on = (name, handler) => {
    try {
      conn.on(name, handler);
    } catch (err) {
      log(`could not register handler '${name}':`, err?.message || err);
    }
  };
  const guarded = (fn) => (data) => {
    try {
      fn(data);
    } catch (err) {
      log('event handler failed:', err?.stack || err?.message || err);
    }
  };

  on('chat', guarded((data) => emitEvent(session, flattenChat(data))));
  on('gift', guarded((data) => emitEvent(session, flattenGift(data))));
  on('like', guarded((data) => emitEvent(session, flattenLike(data))));
  on('member', guarded((data) => emitEvent(session, flattenMember(data))));
  on('roomUser', guarded((data) => {
    const event = flattenRoomUser(data);
    if (event) emitEvent(session, event);
  }));
  on('follow', guarded((data) => emitEvent(session, flattenSocial('follow', data))));
  on('share', guarded((data) => emitEvent(session, flattenSocial('share', data))));
  on('superFanJoin', guarded((data) => emitEvent(session, flattenBarrage('superFanJoin', data))));
  on('superFan', guarded((data) => emitEvent(session, flattenBarrage('superFan', data))));

  on('streamEnd', guarded(() => {
    if (active !== session || session.closing) return;
    session.ended = true;
    sendStatus(session, 'stream_end', { detail: 'The TikTok LIVE stream ended' });
  }));

  on('disconnected', guarded((info) => {
    if (active !== session) return;
    if (session.closing || session.ended) return;
    const code = info && info.code !== undefined ? info.code : 'unknown';
    const reason = info && typeof info.reason === 'string' && info.reason ? `: ${info.reason}` : '';
    sendError(session, {
      class: 'network',
      code: 'websocket_closed',
      retryable: true,
      message: `Connection to TikTok LIVE was closed (code ${code}${reason})`,
    });
  }));

  on('error', guarded((payload) => {
    if (active !== session || session.closing || session.ended) return;
    const info = payload && typeof payload.info === 'string' ? payload.info : 'Connector error';
    const err = payload && payload.exception ? payload.exception : payload;
    const message = err && err.message ? err.message : String(err);
    // Errors raised while establishing the connection are also surfaced by
    // the connect() rejection; only treat post-connect transport errors as
    // session-fatal here. Everything else is logged and ignored so a single
    // undecodable frame never drops a healthy LIVE session.
    if (!session.connected) {
      log(`connector error before connect resolved (${info}): ${message}`);
      return;
    }
    if (/websocket error after connecting/i.test(info)) {
      const classified = classifyError(err);
      if (classified) sendError(session, { ...classified, code: 'websocket_error', class: 'network', retryable: true });
    } else {
      log(`non-fatal connector error (${info}): ${message}`);
    }
  }));
}

async function closeActive() {
  const session = active;
  active = null;
  if (!session) return;
  session.closing = true;
  const conn = session.connection;
  let timer;
  try {
    await Promise.race([
      Promise.resolve().then(() => conn.disconnect()),
      new Promise((resolve) => {
        timer = setTimeout(resolve, DISCONNECT_TIMEOUT_MS);
      }),
    ]);
  } catch (err) {
    log('disconnect failed:', err?.message || err);
  } finally {
    if (timer) clearTimeout(timer);
  }
}

async function handleConnect(command) {
  if (!lib || typeof lib.TikTokLiveConnection !== 'function') {
    sendError(null, {
      class: 'configuration',
      code: 'connector_missing',
      retryable: false,
      message: 'TikTok connector module is unavailable (tiktok-live-connector is not installed).',
    });
    return;
  }
  if (typeof command.username !== 'string') {
    sendError(null, { class: 'configuration', code: 'bad_command', retryable: false, message: 'connect requires a username' });
    return;
  }
  const username = command.username.trim().replace(/^@+/, '').toLowerCase();
  if (!username) {
    sendError(null, { class: 'user_not_found', code: 'invalid_username', retryable: false, message: 'Username is empty.' });
    return;
  }

  await closeActive();

  const apiKey = typeof command.apiKey === 'string' && command.apiKey.trim().length ? command.apiKey.trim() : undefined;
  if (apiKey) rememberSecret(apiKey);

  send({ type: 'status', state: 'connecting', detail: `Connecting to @${username}` });

  let connection;
  try {
    const options = {
      // Resolves room info during connect and throws UserOfflineError when the
      // streamer is not live, which is the signal the engine needs.
      fetchRoomInfoOnConnect: true,
      // Avoid an extra signed gift-list request (and a spurious error event on
      // plans without that endpoint). Gift metadata is embedded in each gift
      // message; extendedGiftInfo is only a fallback.
      enableExtendedGiftInfo: false,
      processInitialData: true,
    };
    if (apiKey) options.apiKey = apiKey;
    connection = new lib.TikTokLiveConnection(username, options);
  } catch (err) {
    const classified = classifyError(err);
    if (classified) sendError(null, classified);
    return;
  }

  const session = new Session(connection, username);
  active = session;
  attachHandlers(session);

  try {
    await connection.connect();
  } catch (err) {
    if (active !== session || session.closing) return;
    const classified = classifyError(err);
    if (classified) sendError(session, classified);
    else log('connect attempt was cancelled');
    return;
  }
  if (active !== session || session.closing) return;
  session.connected = true;
  let roomId;
  try {
    roomId = connection.roomId;
  } catch {
    roomId = undefined;
  }
  sendStatus(session, 'connected', { roomId, detail: `Connected to @${username}` });

  try {
    const info = flattenRoomInfo(connection.roomInfo);
    if (info) emitEvent(session, info);
  } catch (err) {
    log('could not read room info:', err?.message || err);
  }
}

async function handleLine(line) {
  const trimmed = line.trim();
  if (!trimmed) return;
  let command;
  try {
    command = JSON.parse(trimmed);
  } catch {
    log('ignoring malformed command line');
    return;
  }
  if (!command || typeof command !== 'object') return;
  switch (command.type) {
    case 'connect':
      await handleConnect(command);
      break;
    case 'disconnect':
      await closeActive();
      break;
    case 'shutdown':
      shuttingDown = true;
      await closeActive();
      process.exit(0);
      break;
    default:
      log('ignoring unknown command type');
  }
}

function scheduleExit() {
  if (exitScheduled) return;
  exitScheduled = true;
  shuttingDown = true;
  // If graceful disconnect hangs, exit anyway shortly after stdin closes.
  const hardStop = setTimeout(() => process.exit(0), DISCONNECT_TIMEOUT_MS + 1500);
  hardStop.unref?.();
  closeActive().finally(() => process.exit(0));
}

async function main() {
  try {
    lib = await import(CONNECTOR_MODULE);
  } catch (err) {
    log('failed to load connector module:', err?.message || err);
    send({
      type: 'error',
      class: 'configuration',
      code: 'connector_missing',
      retryable: false,
      message: 'TikTok connector module could not be loaded. Reinstall TikTok LIVE Dock or run the connector setup.',
    });
    process.exit(2);
    return;
  }

  const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity, terminal: false });
  let queue = Promise.resolve();
  rl.on('line', (line) => {
    queue = queue.then(() => handleLine(line)).catch((err) => log('command failed:', err?.stack || err?.message || err));
  });
  rl.on('close', () => {
    queue.finally(scheduleExit);
  });
  process.stdin.on('error', () => scheduleExit());
  process.stdout.on('error', () => process.exit(0));
  process.on('SIGINT', () => scheduleExit());
  process.on('SIGTERM', () => scheduleExit());
  process.on('uncaughtException', (err) => {
    log('uncaught exception:', err?.stack || err?.message || err);
    sendError(null, { class: 'unknown', code: 'bridge_internal', retryable: true, message: 'Connector bridge crashed unexpectedly.' });
    process.exit(1);
  });
  process.on('unhandledRejection', (err) => {
    log('unhandled rejection:', err?.stack || err?.message || err);
  });
}

// Unit tests import the flatten/classify helpers without starting the stdin
// loop by setting TLD_BRIDGE_NO_AUTOSTART=1 before importing this module.
if (process.env.TLD_BRIDGE_NO_AUTOSTART !== '1') {
  main();
}
