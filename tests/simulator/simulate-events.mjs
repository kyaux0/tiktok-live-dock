// Standalone simulator runner: starts the real engine in simulator mode,
// connects over the named pipe and prints simulated events as they arrive.
// Every line is prefixed [SIMULATED] and the engine marks events source=simulated.
//
// Usage:
//   node tests/simulator/simulate-events.mjs [--seconds 20] [--interval 180]
//   node tests/simulator/simulate-events.mjs --seconds 10 --json

import { EngineHarness, sleep } from '../integration/helpers.mjs';

const args = process.argv.slice(2);
function argValue(name, fallback) {
  const i = args.indexOf(name);
  return i >= 0 && args[i + 1] ? args[i + 1] : fallback;
}
const seconds = Math.max(1, Number(argValue('--seconds', '20')));
const tickMs = Math.max(1, Math.min(5000, Number(argValue('--interval', '180'))));
const jsonMode = args.includes('--json');

const harness = new EngineHarness({
  prefix: 'simulator-cli',
  config: {
    username: 'sim_creator',
    connectorMode: 'simulator',
    autoReconnect: true,
    logLevel: 'warn',
    updates: {
      autoCheck: false,
      notify: false,
      channel: 'stable',
      manifestBaseUrl: 'https://github.com/kyaux0/tiktok-live-dock',
    },
  },
  env: { TLD_SIM_INTERVAL_MS: String(tickMs) },
});

function describe(e) {
  const who = e.user && e.user.nickname ? `@${e.user.nickname}` : '@—';
  switch (e.kind) {
    case 'connected': return `connected: ${e.detail ?? 'session started'} (${e.username ? '@' + e.username : '@—'})`;
    case 'disconnected': return `disconnected: ${e.detail ?? 'session ended'}`;
    case 'session_start': return `session started: ${e.detail ?? ''}`;
    case 'session_end': return `session ended: ${e.detail ?? ''}`;
    case 'comment': return `comment ${who}: ${e.text ?? ''}`;
    case 'gift': {
      const g = e.gift ?? {};
      const streak = g.streakable ? (g.repeatEnd ? ' streak ended' : ' streak update') : '';
      const counted = g.repeatEnd === false && g.streakable ? ' (not counted yet)' : ` (${g.countedAmount ?? 0} counted, ${g.coins ?? 0} coins)`;
      return `gift ${who}: ${g.name ?? 'gift'} x${g.repeatCount ?? 1}${streak}${counted}`;
    }
    case 'like': return `likes ${who}: +${e.likeCount ?? 0} (total ${e.totalLikes ?? '—'})`;
    case 'join': return `join ${who} (viewers ${e.viewerCount ?? '—'})`;
    case 'follow': return `follow ${who}`;
    case 'share': return `share ${who}`;
    case 'fan_club': return `fan club ${who}: ${e.detail ?? 'Fan Club event'}`;
    case 'like_milestone': return `like milestone: ${e.milestone ?? e.detail ?? ''} (derived)`;
    case 'viewer_stats': return `viewer stats: viewers ${e.viewerCount ?? '—'}${e.totalFollowers != null ? `, followers ${e.totalFollowers}` : ''}`;
    default: return `${e.kind}${e.user ? ` ${who}` : ''}${e.detail ? `: ${e.detail}` : ''}`;
  }
}

let exitCode = 0;
try {
  await harness.start();
  const cmd = await harness.sendCommand('connect', { username: 'sim_creator', mode: 'simulator' });
  if (!cmd.ok) throw new Error(`connect failed: ${cmd.error}`);
  console.log(`Simulator started (tick ${tickMs} ms, ${seconds} s). All events below are SIMULATED test data.`);

  let printed = 0;
  let lastStatsPrint = Date.now();
  const deadline = Date.now() + seconds * 1000;
  while (Date.now() < deadline) {
    const events = harness.frames.filter((f) => f.type === 'event');
    for (; printed < events.length; printed++) {
      const frame = events[printed];
      if (jsonMode) {
        console.log(JSON.stringify({ simulated: true, event: frame.event }));
      } else {
        const time = new Date(frame.event.timestampMs).toISOString().slice(11, 19);
        console.log(`[SIMULATED ${time}] ${describe(frame.event)}`);
      }
    }
    if (!jsonMode && Date.now() - lastStatsPrint >= 2000) {
      const statsFrame = harness.frames.filter((f) => f.type === 'stats').at(-1);
      if (statsFrame) {
        const s = statsFrame.stats;
        console.log(
          `[SIMULATED stats] viewers=${s.viewers} likes=${s.likes} gifts=${s.gifts} coins=${s.coins} ` +
          `follows=${s.newFollowers} events=${s.eventsProcessed} real=${s.realEvents} sim=${s.simulatedEvents}`,
        );
      }
      lastStatsPrint = Date.now();
    }
    await sleep(150);
  }

  // Print any remaining events received before stopping.
  const events = harness.frames.filter((f) => f.type === 'event');
  for (; printed < events.length; printed++) {
    const frame = events[printed];
    if (jsonMode) console.log(JSON.stringify({ simulated: true, event: frame.event }));
    else {
      const time = new Date(frame.event.timestampMs).toISOString().slice(11, 19);
      console.log(`[SIMULATED ${time}] ${describe(frame.event)}`);
    }
  }
  const stats = harness.frames.filter((f) => f.type === 'stats').at(-1)?.stats;
  if (stats) {
    console.log(
      `Simulator finished: ${events.length} event frames, ${stats.simulatedEvents} simulated events processed ` +
      `(real events: ${stats.realEvents}).`,
    );
  }
  if (stats && stats.realEvents !== 0) throw new Error('simulator unexpectedly reported real events');
} catch (err) {
  exitCode = 1;
  console.error(`FAIL simulator: ${err.message}`);
  console.error(harness.diagnostics());
} finally {
  await harness.stop();
}
process.exit(exitCode);
