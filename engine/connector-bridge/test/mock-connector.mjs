// Test-only mock of the small `tiktok-live-connector` surface the bridge uses.
// Behaviour is driven by the username:
//   offline*      -> connect() rejects with UserOfflineError
//   badname*      -> connect() rejects with InvalidUniqueIdError
//   ratelimit*    -> connect() rejects with SignatureRateLimitError
//   authplan*     -> connect() rejects with an error mentioning HTTP 401 Business plan
//   flaky*        -> connect() rejects with ConnectTimeoutError
//   anything else -> connects, emits one of each supported event, then stays open
//                    until disconnect() or the special `streamend` username ends the stream.

function makeError(name, message, extra = {}) {
  const err = new Error(message);
  Object.defineProperty(err, 'name', { value: name });
  Object.defineProperty(err, 'constructor', { value: { name } });
  return Object.assign(err, extra);
}

export class TikTokLiveConnection {
  constructor(username, options = {}) {
    this.username = username;
    this.options = options;
    this.roomId = '';
    this.roomInfo = null;
    this.listeners = new Map();
    this.disconnected = false;
    this._timers = [];
  }

  on(name, fn) {
    if (!this.listeners.has(name)) this.listeners.set(name, []);
    this.listeners.get(name).push(fn);
    return this;
  }

  emit(name, payload) {
    const list = this.listeners.get(name) || [];
    for (const fn of [...list]) fn(payload);
  }

  async connect() {
    if (this.username.startsWith('offline')) {
      throw makeError('UserOfflineError', "The requested user isn't online :(");
    }
    if (this.username.startsWith('badname')) {
      throw makeError('InvalidUniqueIdError', `Invalid uniqueId: ${this.username}`);
    }
    if (this.username.startsWith('ratelimit')) {
      throw makeError('SignatureRateLimitError', 'Rate limited by signing provider, retry later');
    }
    if (this.username.startsWith('authplan')) {
      throw makeError('InvalidResponseCompositeError', 'Euler Stream responded with HTTP 401: requires a Business plan (API key required)');
    }
    if (this.username.startsWith('flaky')) {
      throw makeError('ConnectTimeoutError', 'Connection timed out after 10000 ms');
    }
    this.roomId = '7000000000000000001';
    this.roomInfo = {
      data: {
        owner: { id: '42', display_id: this.username, follow_info: { follower_count: 12345 } },
        stats: { like_count: 6789, total_user: 999 },
      },
    };
    this._later(() => {
      if (this.disconnected) return;
      this.emit('chat', {
        common: { msgId: 'm-chat-1', createTime: '1766000000000' },
        user: { id: '1001', displayId: 'alice', nickname: 'Alice' },
        content: 'hello from mock',
      });
      this.emit('gift', {
        common: { msgId: 'm-gift-1', createTime: '1766000000001' },
        user: { id: '1002', displayId: 'bob', nickname: 'Bob' },
        giftId: '5655',
        repeatCount: 3,
        repeatEnd: 0,
        gift: { name: 'Rose', diamondCount: 1, type: 1 },
      });
      this.emit('gift', {
        common: { msgId: 'm-gift-2', createTime: '1766000000002' },
        user: { id: '1002', displayId: 'bob', nickname: 'Bob' },
        giftId: '5655',
        repeatCount: 3,
        repeatEnd: 1,
        gift: { name: 'Rose', diamondCount: 1, type: 1 },
      });
      this.emit('like', {
        common: { msgId: 'm-like-1', createTime: '1766000000003' },
        user: { id: '1003', displayId: 'carol', nickname: 'Carol' },
        count: 5,
        total: '123',
      });
      this.emit('member', {
        common: { msgId: 'm-member-1', createTime: '1766000000004' },
        user: { id: '1004', displayId: 'dave', nickname: 'Dave' },
        memberCount: 77,
      });
      this.emit('roomUser', { common: { createTime: '1766000000005' }, total: '88', totalUser: '900' });
      this.emit('follow', {
        common: { msgId: 'm-follow-1', createTime: '1766000000006' },
        user: { id: '1005', displayId: 'erin', nickname: 'Erin' },
      });
      this.emit('share', {
        common: { msgId: 'm-share-1', createTime: '1766000000007' },
        user: { id: '1006', displayId: 'frank', nickname: 'Frank' },
      });
      this.emit('superFanJoin', {
        common: { msgId: 'm-fan-1', createTime: '1766000000008' },
        user: { id: '1007', displayId: 'grace', nickname: 'Grace' },
      });
    }, 20);
    this._later(() => {
      if (this.disconnected) return;
      if (this.username.includes('streamend')) {
        this.emit('streamEnd', { action: 1 });
        this.emit('disconnected', { code: 1000, reason: 'stream ended' });
      } else if (this.username.includes('drop')) {
        this.emit('disconnected', { code: 1006, reason: 'connection dropped' });
      }
    }, 80);
    return { isConnected: true, isConnecting: false, roomId: this.roomId, roomInfo: this.roomInfo, availableGifts: null };
  }

  _later(fn, ms) {
    const timer = setTimeout(() => {
      if (!this.disconnected) fn();
    }, ms);
    this._timers.push(timer);
  }

  async disconnect() {
    this.disconnected = true;
    for (const timer of this._timers) clearTimeout(timer);
    this._timers = [];
  }
}

export const WebcastEvent = {
  CHAT: 'chat',
  GIFT: 'gift',
  LIKE: 'like',
  MEMBER: 'member',
  ROOM_USER: 'roomUser',
  FOLLOW: 'follow',
  SHARE: 'share',
};
