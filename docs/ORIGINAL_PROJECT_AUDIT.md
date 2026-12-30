# Original project audit (legacy v3.x)

This audit covers the legacy source found at `tiktok-live-dock-v3.2/` (and the
public repository `https://github.com/kyaux0/tiktok-live-dock` at the start of
this work). The legacy folder was treated as read-only and was not modified.

## 1. What the legacy project is

- **Entry point**: `server.js` (~2,300 lines, ES modules), started by `start.bat`
  which runs `npm install` on first launch and then `npm start`.
- **Runtime**: Node.js + npm installed manually by the user.
- **Dependencies** (`package.json`, `package-lock.json`):
  - `express` ^5.2.1 (serves `public/`)
  - `ws` ^8.21.3 (WebSocket server)
  - `tiktok-live-connector` ^2.4.4 (lockfile resolves **2.4.4**)
  - `systeminformation` ^5.33.1 (declared; hardware monitoring is marked
    unsupported in the README and the feature is not surfaced in the dashboard)
- **UI**: two browser pages in `public/`, intended to be added to OBS as
  **Custom Browser Docks** pointing at `http://localhost:3000/` and
  `http://localhost:3000/alerts.html`. No native plugin, no installer, no OBS
  API integration.
- **Local endpoints**: HTTP on port **3000**, WebSocket on port **3001**, both
  hard-coded, bound on all local interfaces (`app.listen(3000)` / `new
  WebSocketServer({ port: 3001 })`).
- **Files written in the project folder**: `dock-config.json` (username),
  `sound-config.json` (sound settings), `sounds/custom/` (custom WAV files).
- **License**: README and `package.json` declare **ISC**; no `LICENSE` file was
  present in the legacy folder or repository metadata at audit time.

## 2. Feature inventory (legacy)

| Area | Legacy behaviour | Verified in source | v4.0 disposition |
| --- | --- | --- | --- |
| Connection | `TikTokLiveConnection` with `enableExtendedGiftInfo: false`; user enters username and clicks **Save & Connect**; no auto-connect on dashboard load | Yes | Kept as explicit Start/Stop in Session dock; credentials never requested |
| Events | Chat/comment, gift (incl. streaks), like, member/join, follow, share, Fan Club | Yes (`WebcastEvent` handlers) | Normalized typed events; all preserved, plus viewer statistics and derived like milestones |
| Viewers | From room info (`roomInfo` / room user events) | Yes | Preserved; room info is read via bridge and viewer updates are normalized |
| Likes | Tracks total likes; like-milestone sound at 500 | Yes | Preserved; milestone threshold configurable, derived events labelled as such |
| Gifts / coins | Diamond count × repeats, coin USD estimate `0.005` | Yes | Preserved with configurable coin value; streak updates counted only at `repeatEnd` where the connector provides it; labelled estimate |
| Followers | Total channel followers from room info; new follows during session | Yes | Preserved; total can be `null` when unavailable (never invented) |
| Fan Club | Displayed as generic Fan Club activity | Yes | Preserved, subtype detail shown when connector supplies it |
| Shares | Not displayed in legacy feeds (README does not list shares) | Yes | Added (connector already emits social/share events) |
| Reconnect | Scheduled reconnect after drops, with a new username reconnect path | Yes | Reworked into classified errors + exponential backoff with jitter, duplicate suppression, generation tags and clean stop |
| Duplicate events | No explicit de-duplication | Yes | Bounded dedupe set by provider message ID |
| Config | `dock-config.json` username; `sound-config.json` sound cues | Yes | Validated `config.json` + separate `secrets.json`; legacy JSON is not auto-imported (clean start) |
| Sound alerts | Global enable, join chime, per-cue enable/volume/custom file for follow/gift/likes; play in browser via HTML audio | Yes | Preserved and improved: built-in chime/pop/coin WAVs + custom PCM WAV, preview buttons; now played from the OBS process so stream audio can capture them; disabled by default |
| Statistics dashboard | Status pill, viewers, likes, followers, new followers, diamonds, USD estimate, username, sound controls | Yes | Native Statistics dock + top gifters, duration, event counters, update banner |
| Alerts dashboard | Combined feed; joins auto-hide after 5 s; comments, gifts, follows, joins, Fan Club | Yes | Native Alerts dock with per-type visibility and configurable join-alert duration |
| Activity feed | Legacy browser dashboard feed | Partial | Dedicated native Activity dock with typed rows, filters, `SIM` markers and lifecycle rows |
| Session history | None | Yes | SQLite sessions table, Session dock history table, retention controls |
| Event history | None (in-memory only) | Yes | SQLite events table with configurable days/max rows, batch writer |
| Settings UI | Username + sound controls split across pages | Yes | Unified native Settings dock (stream/counting, alerts, sounds, API key, updates, retention, log level) |
| Test mode / simulator | None (README lists test mode as not supported) | Yes | Built-in simulator with `source: "simulated"`, `simulatedEvents` counters and `SIM` row badges |
| OBS integration | Manual browser dock URLs pasted by the user | Yes | Native plugin registered via `obs_frontend_add_dock_by_id`, five docks, OBS streaming state awareness, first-run reveal of Statistics |
| Update system | None; user manages git/npm manually | Yes | Signed update manifest, updater, journal/backup/rollback, LIVE-session protection |
| Diagnostics | Console output only | Yes | Rotating engine logs, log-level setting, engine diagnostics in Statistics/Settings, structured IPC errors |
| Hardware monitoring | Declared dependency, README says unsupported, no dashboard feature | Yes | Not migrated: it was never a real feature; `systeminformation` dependency dropped |

## 3. Code-level findings and limitations

1. **Monolithic server**: connection handling, config, sound state, HTTP and
   WebSocket broadcast all live in one `server.js`. Any UI state change touches
   the same event loop as the TikTok connection.
2. **Browser UI cost in OBS**: two CEF browser docks are required. In OBS this
   adds Chromium renderer memory and GPU/CPU overhead that competes with games;
   browser dock pages are also easy to close or navigate by mistake.
3. **Unprotected localhost services**: Express and WebSocket listen without
   authentication or origin checks. Any local process (and potentially a web
   page via WebSocket) can connect to ports 3000/3001, read LIVE activity and
   send username/reconnect or sound-control messages. Ports are fixed, so two
   instances or an unrelated app conflict.
4. **No persistent history**: closing the server loses counters and sessions;
   a crash loses the session summary. No retention policy exists because
   nothing is stored.
5. **Weak failure handling**: reconnect delays are fixed-ish; there is no
   explicit error classification, no backoff/jitter, no dedupe, and sound
   config parsing errors are logged as stack traces while the rest of startup
   continues. An empty `sound-config.json` in the legacy folder produces a
   parse error on every launch.
6. **Manual installation and upgrades**: users must install Node.js, clone or
   download the folder, let `start.bat` run `npm install`, and paste URLs into
   OBS. Upstream `tiktok-live-connector` changes require re-running npm; there
   is no version pinning guidance, checksum or update notice.
7. **No automated tests or CI**: `npm test` is the npm placeholder that exits 1.
   No linting, formatting or build checks exist.
8. **Config handling**: `sound-config.json` writes are non-atomic and
   `loadSoundConfig` assumes valid JSON. Username validation is minimal and
   reload/reconnect paths are intertwined with WebSocket message handling.
9. **Dependency footprint**: `express`, `ws`, `systeminformation` and the full
   connector dependency tree run for the whole session; `systeminformation` is
   unused by the product.
10. **Stray file**: `aqtinstall.log` exists in the local legacy folder; it is
    unrelated to the application and is not part of v4.

## 4. What must be preserved

- Simple username entry with an explicit **Start/Stop** action; no TikTok
  password, cookies or login.
- Event coverage: comments, gifts with streak handling, likes, follows, joins,
  shares, Fan Club, viewers, room info; per-session totals and estimated USD.
- Sound alerts disabled by default; follow/gift/like-milestone cues, join
  chime, custom WAV support; 500-like milestone default.
- Join alerts that auto-hide after ~5 seconds (now configurable).
- Dark, compact, information-dense dashboard suitable for narrow OBS docks.
- Local-only operation, no mandatory cloud account.

## 5. What was deliberately replaced or dropped

| Legacy item | Decision | Reason |
| --- | --- | --- |
| Express HTTP dashboard + WebSocket | Replaced by native Qt docks + named-pipe IPC | Removes browser/CEF overhead and exposed localhost ports; integrates with OBS |
| `systeminformation` | Dropped | Never a working feature; avoids unneeded native probes and dependency |
| Browser HTML audio playback | Replaced by OBS-process WAV playback | Works without CEF docks, capturable by OBS audio sources, no autoplay restrictions |
| `dock-config.json` / `sound-config.json` import | Not imported; defaults created | Legacy files are tiny and malformed in practice; migration would risk carrying invalid values. Username is re-entered once in Session dock |
| Hard-coded ports 3000/3001 | Removed | No listening sockets; named pipe per user |
| Unpinned update model (`^2.4.4`) | Pinned `tiktok-live-connector@2.6.0` + upstream watch workflow | Protocol compatibility requires deliberate testing before upgrading |

## 6. Legacy licensing notes

- Legacy `README.md` states ISC; `package.json` says `ISC`; no license file or
  GitHub license metadata was found at audit time.
- `tiktok-live-connector` was already an AGPL-3.0-only dependency in the legacy
  project. v4 keeps it in an isolated sidecar; see `docs/LICENSING.md` for the
  redistribution decision the owner must confirm.

## 7. Audit conclusion

The legacy product proved the value of the feature set and the reliability of
`tiktok-live-connector`, but its runtime shape (Node + Express + browser docks)
is the main source of overhead and fragility. v4 keeps the connector and the
user-facing feature set, moves state and persistence into a dedicated native
engine, and replaces browser docks with native Qt docks. No legacy runtime
code, file or dependency is required by the new repository.
