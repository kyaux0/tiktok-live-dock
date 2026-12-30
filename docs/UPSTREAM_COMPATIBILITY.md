# Upstream compatibility: TikTok connectivity

TikTok LIVE connectivity is the largest external risk for this project. The
product depends on `tiktok-live-connector`, which uses TikTok's unofficial
webcast protocol. TikTok can change that protocol or its anti-bot requirements
at any time.

## 1. Pinned versions

| Component | Version | License | Pin location |
| --- | --- | --- | --- |
| `tiktok-live-connector` | **2.6.0** (exact) | AGPL-3.0-only | `engine/connector-bridge/package.json`, `package-lock.json` |
| Node.js runtime | **22.24.0 LTS** (`win-x64`) | Node.js MIT-style license | `scripts/fetch-node-runtime.ps1` / `scripts/package.ps1` (`-NodeVersion`) |
| Connector dependency tree | lockfile-pinned | mixed permissive + AGPL | `engine/connector-bridge/package-lock.json` |
| Legacy connector | `^2.4.4` (lock resolved 2.4.4) | AGPL-3.0-only | Legacy project (reference only, not used by v4) |

The Node zip is verified against the official `SHASUMS256.txt` before it is
bundled. The upstream npm package is installed by `npm ci` from the lockfile.

## 2. What is tested (and what is not)

| Check | Status |
| --- | --- |
| Bridge flattening/error tests with mocked connector (15 tests) | Passed locally (`npm test`) |
| Engine normalization/stats/reconnect tests with simulator/fake bridge | Passed locally (`cargo test --workspace --locked`, integration tests) |
| Real TikTok reachability from the bridge | Earlier local OBS smoke log reached TikTok and received a classified `user_offline` error for an offline account (`alexxmustdie`), using `tiktok-live-connector` 2.6.0 |
| Full real LIVE event stream (chat, gifts incl. streak end, likes, follows, joins, shares, Fan Club, room stats, stream end, reconnect) | **Not verified in this build environment** — no active broadcaster/test LIVE was available |
| Signed GitHub update round trip with the real owner key | **Not verified** — private key is not in the repository; tested locally with a test key and localhost server |
| Extended gift metadata (`enableExtendedGiftInfo: true`) | Deliberately **disabled** (same as legacy); avoids extra signing/info requirements and keeps payloads small |

Release gate: a full real LIVE smoke test must be completed and recorded
before calling a build production-ready. Until then, treat the connector path
as "expected to work via the pinned upstream library" and document it as
unverified in `docs/IMPLEMENTATION_STATUS.md`.

## 3. Event coverage (from the bridge)

The bridge subscribes to and flattens the connector events the product
supports:

- chat/comment (user, nickname, text)
- gift (gift id/name, repeat count, diamond count, streak state, `repeatEnd`)
- like (count, total likes)
- member/join (user; does not invent a viewer count)
- follow
- share (social event)
- Fan Club (subtype detail when present)
- room user / viewer count updates and room info (followers, likes, viewers)
- stream end and connection status/errors

Unsupported/unknown connector events are ignored safely. Normalization,
dedupe, statistics and persistence happen in Rust, not in the bridge, so
changing the connector stays isolated.

## 4. Error handling and signing requirements

- The bridge classifies connector failures: user offline, invalid username,
  rate limited, auth/API key, network/socket errors, configuration/load errors,
  and stream end (reported as status, not necessarily an error).
- The engine retries only retryable classes, with exponential backoff and
  jitter, capped; permanent failures surface a clear message. Auto-reconnect
  can be turned off in Settings.
- TikTok requests signing/anti-bot tokens. `tiktok-live-connector` handles this
  through its own signing integration; an optional **Euler Stream API key** can
  be entered in Settings to use the service's API key features. The key is
  stored in `secrets.json` and redacted from logs. No password, cookie or
  session token is requested, and this project does not bypass TikTok's
  security mechanisms or implement unauthorized access.
- If TikTok changes signing requirements, the fix belongs upstream (or in the
  service the user chooses). Wait for an upstream release, test it, then bump
  the pin as below.

## 5. Updating `tiktok-live-connector` (maintainer procedure)

1. **Detect**: the scheduled `upstream-watch` workflow compares the exact pin
   with `npm view tiktok-live-connector version` weekly (and on demand) and
   opens one issue when newer. It never changes code or publishes.
2. **Inspect**: read upstream release notes/changelog, license and breaking
   changes. Confirm the new version does not add unacceptable terms/dependencies.
3. **Pin**:
   ```powershell
   cd engine\connector-bridge
   npm install --save-exact tiktok-live-connector@<new-version>
   npm test
   ```
   Review `package.json` (exact version, no `^`) and the lockfile diff.
4. **Test**:
   - `npm test` (bridge tests; add cases for new event fields/error classes)
   - `cargo test --workspace --locked` in `engine/`
   - `node tests/integration/engine-e2e.mjs`, `engine-reconnect-e2e.mjs`,
     `updater-e2e.mjs`
   - `build-all.ps1` (Qt tests) and `tests/integration/installer-e2e.ps1`
   - **Real LIVE smoke**: start monitoring on a test account that is LIVE;
     verify comments, gifts (including a streak ending), likes, follows, joins,
     shares, Fan Club, viewer counts, stream end, reconnect after a brief
     network interruption, and session history. Record date/account/version.
5. **Document**: update this file, `CHANGELOG.md`, `THIRD_PARTY_NOTICES.md`
   (version/license), and `docs/IMPLEMENTATION_STATUS.md`.
6. **Release**: follow `docs/RELEASING.md`; do not ship untested connector
   changes. If the new connector breaks, revert the pin/lockfile commit and
   keep the previous known-good version.

## 6. Compatibility matrix (maintained by release testing)

| App version | Connector | Node bundled | Real LIVE verified | Notes |
| --- | --- | --- | --- | --- |
| 4.0.0 | 2.6.0 | 22.24.0 | **No** (offline-user response only) | Initial v4 line; requires owner LIVE smoke test before production claim |
| Legacy v3.x | 2.4.4 lock | user-installed | Historically used by the legacy app | Reference only |

## 7. Known protocol limitations

- TikTok's webcast protocol is unofficial and undocumented; events can be
  missing or delayed, and some event types depend on account/stream settings
  and connector support.
- Extended gift metadata is disabled, so gift names/ids/diamond counts come
  from the standard event payload; some gifts may show IDs or names differently
  across connector versions.
- Total follower counts and some room metrics are only available when TikTok
  sends them; the UI shows `—`/`null` instead of guessing.
- Like totals and coin/USD values are what the connector reports and a
  user-configurable estimate, not official TikTok figures.
- The bundled Node sidecar is a separate process; if antivirus removes or
  blocks `node.exe`, live mode reports connector runtime missing while the
  simulator still works.

## 8. Upstream watch workflow details

`.github/workflows/upstream-watch.yml` runs weekly and on `workflow_dispatch`.
It reads the pinned dependency from `engine/connector-bridge/package.json`,
queries npm for the latest version and license, and if different opens at most
one issue titled `Upstream: tiktok-live-connector <version> available` with the
checklist above. It needs `issues: write` permission (set in the workflow) and
the default `GITHUB_TOKEN`. It has not yet run on GitHub from this build
environment; validate it on the first scheduled/manual run after publication.
