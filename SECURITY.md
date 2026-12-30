# Security policy

## Supported versions

| Version | Supported |
| --- | --- |
| 4.0.x | Yes (current development line) |
| Legacy v3.x browser/Node implementation | No — superseded; report only if it affects v4 |

## Reporting a vulnerability

**Do not open a public issue for security problems.** Use GitHub's private
vulnerability reporting on the repository (**Security > Advisories > Report a
vulnerability**, `https://github.com/kyaux0/tiktok-live-dock/security/advisories/new`).

Include:

- affected version (`TikTok LIVE Dock` version, OBS version, Windows version);
- a description of the issue and its impact;
- minimal reproduction steps or a proof of concept;
- relevant logs with `engine.token`, `secrets.json`, API keys and personal data
  removed.

Do not include real credentials or another person's private data. We aim to
acknowledge reports as time permits (this is a volunteer project), agree on a
fix and disclosure timeline with you, and credit reporters who want credit.
Please give us a reasonable window to release a fix before public disclosure.

## In scope

- IPC authentication bypass, token leakage through logs/snapshots/errors, or a
  local non-privileged process gaining engine control or event data through the
  named pipe.
- Update system: manifest signature bypass, accepting an unsigned/tampered
  package, SHA-256-only acceptance, path traversal or unsafe extraction
  (zip slip, absolute paths, unexpected files), installing while OBS/engine is
  running, bypassing LIVE-session protection, or privilege escalation through
  the updater/elevated helper.
- DLL search-order/hijacking or insecure file permissions in the installed
  layout that let a lower-privileged user replace plugin/backend files.
- Unsafe handling of untrusted input: malformed IPC frames, malformed TikTok
  payloads/JSON from the bridge, config/API-key injection, log injection or
  secret exposure in logs/notices.
- Installer/uninstaller deleting or overwriting files outside the intended
  OBS/plugin-data/user-data paths.
- Database handling that corrupts data or executes unintended SQL from external
  input (it should not; values are parameterized).

## Out of scope

- Malware or an attacker already running as the same Windows user (the token
  file, SQLite database, config and updater are user-owned; same-user malware
  can read/modify user data).
- Physical access, compromised Windows/admin account, or disabled OS security.
- TikTok's own service, protocol changes, account bans, rate limits or API
  terms; `tiktok-live-connector` vulnerabilities should be reported upstream to
  its maintainers (and to us if our bridge makes them worse).
- OBS Studio or Qt vulnerabilities without a v4-specific exploit path.
- The installer binaries not being Authenticode-signed yet (SmartScreen
  warnings are expected; this is a release-signing task, not a vulnerability
  in the update manifest signatures).
- Issues that require the user to weaken Windows security, disable antivirus,
  run OBS as administrator unnecessarily, or bypass TikTok security mechanisms.

## Security design summary

- **No network listener**: plugin and engine open no TCP/UDP port. IPC is a
  per-user Windows named pipe with a random 32-byte token regenerated each
  launch, constant-time comparison, protocol version check, 1 MiB frame cap
  and bounded queues. The IPC client never sends the token over the network.
  The engine never exposes `secrets.json`; snapshots report only
  `apiKeySet`.
- **No TikTok password/cookies**: the app asks only for a public username and
  an optional Euler Stream API key. It does not bypass TikTok security or
  implement unauthorized access methods; signing/anti-bot handling belongs to
  the pinned upstream connector and its optional signing service.
- **Secrets**: API key stored separately in `secrets.json` with user-only ACL
  where supported and redacted from logs/errors. Custom WAV paths are validated
  and only `.wav` files are opened by the sound player.
- **Updates**: Ed25519 signature over a canonical manifest payload using an
  embedded public key and key id; package size and SHA-256 verification;
  allow-listed extraction with zip-slip/path normalization and size caps; no
  execution of downloaded content; staged, journaled install with backup,
  post-copy hash verification and rollback; interrupted installs recovered on
  next run. OBS is never overwritten while running and never force-closed
  without explicit user action; "Update now" is deferred during an active LIVE
  stream. Elevated apply helper does only the file transaction for protected
  OBS folders; OBS is relaunched unelevated.
- **Uninstall**: NSIS and quick script refuse while OBS is running, stop only
  engine processes belonging to the selected backend and refuse to delete an
  unexpected plugin-data folder.
- **Installer test mode**: `/DTLD_TEST_INSTALL` build is separate and uses temp
  paths via environment variables; the production installer requires admin and
  only writes OBS/plugin-data/registry locations.
- **Dependencies**: Rust versions locked in `Cargo.lock`; bridge versions locked
  with exact pin/`package-lock.json`; `npm audit --omit=dev --audit-level=high`
  runs in CI. Upstream connector updates require manual review and a LIVE smoke
  test.

## Known limitations

- `secrets.json` is protected by file permissions, not Windows Credential
  Manager/DPAPI encryption; an attacker running as the same user can read it.
- Installer/setup binaries are not Authenticode-signed in this repository
  state; updates are signed at the manifest/package-hash level. The owner
  should add code signing before wide distribution.
- Official update manifests are not yet published, and the private key for the
  embedded release public key is intentionally absent from the repository. The
  owner must manage that key; see `docs/RELEASING.md`.
- The IPC token protects against other users and casual local processes; it is
  not a sandbox against same-user malware.
- TikTok connectivity depends on an unofficial upstream protocol and an
  AGPL-3.0-only sidecar; see `docs/LICENSING.md` and
  `docs/UPSTREAM_COMPATIBILITY.md`.
- No Linux/macOS build is supported or tested in v4.0.
