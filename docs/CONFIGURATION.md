# Configuration and persistence

Settings are stored per Windows user in `%LOCALAPPDATA%\TikTokLIVEDock\`
(override for tests with `TLD_DATA_DIR`). The engine is the only writer; the
plugin edits settings through validated IPC commands.

## 1. Files

| File | Purpose |
| --- | --- |
| `config.json` | Validated settings (schema 1). Written atomically (temp file + rename). Unknown/missing fields fall back to defaults. If JSON parsing fails, the file is moved to `config.broken.json` and defaults are used so the engine can still start. |
| `secrets.json` | Optional Euler Stream API key only. Created with user-only ACL where supported; never included in snapshots, logs or config broadcasts. Write UTF-8 **without BOM** if you edit it manually. |
| `tld.db` (+ `tld.db-wal`, `tld.db-shm`) | SQLite database with `sessions` and `events` tables (WAL mode). |
| `engine.token` | Per-launch random IPC token (deleted on clean shutdown). Never share or commit it. |
| `runtime.json` | Engine PID/pipe/version diagnostics (no secrets). |
| `last-exit.json` | Written on clean shutdown; used only for diagnostics. |
| `update-status.json` | Present while the updater runs; progress/final state for the Settings dock. |
| `updates/` | Update staging/backups/install journal (`install-journal.json`) and recovery data. |
| `logs/engine.log.YYYY-MM-DD` | Daily rolling engine log; level controlled by `logLevel`. |
| `docks-introduced.flag` | Set after the first-run Statistics dock reveal; delete to repeat onboarding. |

A UTF-8 BOM in `config.json` makes `serde_json` treat it as unreadable; the
engine quarantines it as `config.broken.json` and starts with defaults. If you
edit `config.json` with a tool that adds a BOM, re-save as UTF-8 without BOM.
Using the docks' Settings screen avoids this entirely.

## 2. Settings reference (`config.json`)

All fields are optional when hand-editing; missing fields take defaults. The
engine validates and clamps values on load and on every save; corrections are
broadcast back to the UI. `scripts`/tests use the same schema.

### Top level

| Field | Default | Allowed / validation |
| --- | --- | --- |
| `schema` | `1` | Always set to 1; not user-changeable |
| `username` | `""` | 2–24 chars, letters/digits/`_`/`.`; optional leading `@` stripped; rejected if invalid |
| `connectorMode` | `"live"` | `live` or `simulator` (anything else becomes `live`) |
| `autoReconnect` | `true` | boolean |
| `coinUsdValue` | `0.005` | 0.0–1.0, finite; rough estimate per coin, **not** an official payout rate |
| `logLevel` | `"info"` | `error`, `warn`, `info`, `debug`, `trace` |

### `sound` (alert sounds are disabled by default)

| Field | Default | Notes |
| --- | --- | --- |
| `globalEnabled` | `false` | Master switch |
| `joinAlertsEnabled` | `true` | Play chime cue on viewer joins when master is on |
| `likeMilestoneValue` | `500` | 10–1,000,000; emit derived like-milestone events at each multiple |
| `follow` | `{enabled:false, volume:0.8, sound:"chime"}` | Cue |
| `gift` | `{enabled:false, volume:0.8, sound:"coin"}` | Cue; streakable gifts chime only on `repeatEnd` |
| `likeMilestone` | `{enabled:false, volume:0.8, sound:"pop"}` | Cue |

Cue fields: `enabled` (bool), `volume` (0.0–1.0, clamped; non-finite → 0.8),
`sound` (`chime`, `pop`, `coin`, `custom`, `none`), `customPath` (absolute path
to `.wav`, max 260 chars; used only when `sound` is `custom`). If `custom` has
no valid path it falls back to `chime`. Built-in sounds live in
`<plugin-data>/sounds/`; custom sounds must be uncompressed PCM WAV.

### `alerts`

| Field | Default | Notes |
| --- | --- | --- |
| `showComments` | `true` | Chat events in Alerts dock |
| `showGifts` | `true` | Gift events |
| `showFollows` | `true` | Follow events |
| `showJoins` | `true` | Join events |
| `showShares` | `true` | Share events |
| `showFanClub` | `true` | Fan Club events |
| `showLikeMilestones` | `true` | Derived milestone events |
| `joinAlertSeconds` | `5` | 1–60 s auto-hide for join alerts |

The Activity dock always shows all event types (subject to its own type filter);
these booleans control the Alerts dock cards.

### `retention`

| Field | Default | Allowed | Effect |
| --- | --- | --- | --- |
| `eventRetentionDays` | `30` | 1–365 | Older event rows are pruned |
| `maxStoredEvents` | `50000` | 100–1,000,000 | Newest N event rows are kept |
| `sessionRetentionDays` | `180` | 1–3650 | Older ended session rows are pruned |

Tightened limits are applied when settings are saved (and at startup /
periodically). Events stored in SQLite are for history; the in-memory recent
list is separately bounded (200 rows in snapshots).

### `updates`

| Field | Default | Notes |
| --- | --- | --- |
| `autoCheck` | `true` | Asynchronous check after startup; never blocks OBS startup |
| `notify` | `true` | Show an in-OBS notice and update banner when an update is available |
| `channel` | `"stable"` | `stable` or `beta` |
| `manifestBaseUrl` | `https://github.com/kyaux0/tiktok-live-dock` | `https://`, or `http://127.0.0.1` / `http://localhost` for tests; trailing slash stripped; other URLs fall back to default. Manifest URL is `<base>/releases/download/update-channel/<channel>.json` |

## 3. SQLite schema (version 1, `PRAGMA user_version = 1`)

```sql
CREATE TABLE sessions (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  started_ms INTEGER NOT NULL,
  ended_ms INTEGER,
  username TEXT NOT NULL DEFAULT '',
  mode TEXT NOT NULL DEFAULT 'live',
  end_reason TEXT,
  peak_viewers INTEGER NOT NULL DEFAULT 0,
  viewers INTEGER NOT NULL DEFAULT 0,
  likes INTEGER NOT NULL DEFAULT 0,
  total_followers INTEGER,
  new_followers INTEGER NOT NULL DEFAULT 0,
  gifts INTEGER NOT NULL DEFAULT 0,
  coins INTEGER NOT NULL DEFAULT 0,
  events_processed INTEGER NOT NULL DEFAULT 0,
  real_events INTEGER NOT NULL DEFAULT 0,
  simulated_events INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_sessions_started ON sessions(started_ms DESC);

CREATE TABLE events (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  session_id INTEGER,
  event_id TEXT NOT NULL,
  kind TEXT NOT NULL,
  source TEXT NOT NULL,           -- real | simulated | derived | system
  timestamp_ms INTEGER NOT NULL,
  user_id TEXT, nickname TEXT, text TEXT,
  gift_name TEXT, gift_id TEXT, repeat_count INTEGER, diamond_count INTEGER,
  counted_amount INTEGER, coins INTEGER,
  like_count INTEGER, total_likes INTEGER, viewer_count INTEGER,
  milestone INTEGER, detail TEXT
);
CREATE INDEX idx_events_session ON events(session_id, id);
CREATE INDEX idx_events_ts ON events(timestamp_ms);
```

- A session row is created when monitoring starts and ended (with final
  counters and `end_reason`) on stop, disconnect or engine shutdown. A crash
  can leave `ended_ms` NULL; this is shown as unfinished rather than hidden.
- Event rows are written by a dedicated blocking task in batches (up to 200
  rows per transaction, flush at most every 250 ms).
- Migrations are applied sequentially by `user_version`; a database with a
  newer schema version than the engine supports is refused (falls back to
  in-memory) rather than modified.
- If the on-disk DB cannot be opened, the engine uses an in-memory database for
  the session and logs the error; file history is not corrupted.

## 4. Data clearing

The Session dock has **Clear event history** and **Clear session history**
buttons (confirmation required) and a **Refresh** button. To remove everything,
uninstall with `-RemoveUserData` (quick uninstall script) or delete
`%LOCALAPPDATA%\TikTokLIVEDock` while OBS is closed.

## 5. Environment overrides (testing/support)

| Variable | Used by | Effect |
| --- | --- | --- |
| `TLD_DATA_DIR` | engine + plugin | Data directory (default `%LOCALAPPDATA%\TikTokLIVEDock`) |
| `TLD_PIPE_NAME` | engine + plugin | Named pipe override for tests/portable runs |
| `TLD_BACKGROUND` | engine | Set by the plugin for its GUI-less child engine (diagnostic hook) |
| `TLD_BRIDGE_DIR` | engine | Connector bridge directory override (tests/reconnect) |
| `TLD_NODE_PATH` | engine | Node executable override (defaults to bundled `node.exe`) |
| `TLD_ENGINE_PATH` | plugin | Engine executable override |
| `TLD_PLUGIN_DATA_DIR` | plugin | Backend data directory override |
| `TLD_SOUNDS_DIR` | plugin | Built-in sounds directory override |
| `TLD_SIM_INTERVAL_MS` | engine simulator | Tick interval 1–5000 ms (default 180) |
| `TLD_UPDATER_PATH` | engine | Updater executable override |
| `TLD_BRIDGE_CONNECTOR_MODULE`, `TLD_BRIDGE_NO_AUTOSTART` | engine → bridge | Test hooks: connector module override and disable bridge auto-connect (used by fake-bridge tests) |
| `TLD_APP_NAME`, `TLD_PLUGIN_VERSION`, `TLD_PROTOCOL_VERSION` | plugin/engine | Build/packaging identifiers passed by the plugin and installer; not user settings |
| `TLD_DEFAULT_MANIFEST_BASE_URL` | engine build (`option_env!`) | Compile-time manifest base URL override for staging builds |
| `TLD_ENGINE_EXE`, `TLD_UPDATER_EXE` | integration tests | Explicit test binary paths |
| `TLD_FORCE_ELEVATED`, `TLD_FORCE_DIRECT_INSTALL`, `TLD_DISABLE_ELEVATION` | updater tests | Force transaction/elevation paths for deterministic tests; never set in normal use |
| `TLD_TEST_OBS_DIR`, `TLD_TEST_PLUGIN_DATA_DIR` | NSIS `/DTLD_TEST_INSTALL` build only | Redirect the non-admin test installer to temp paths |

These overrides exist for tests, portable copies and support. Normal installs
do not need any of them. IPC authentication always uses the per-launch
`engine.token` file; there is no environment-variable token override.
