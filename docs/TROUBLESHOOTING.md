# Troubleshooting

## 1. Where to look first

| Information | Location |
| --- | --- |
| OBS log | OBS **Help > Log Files > View Current Log**; search for `[tiktok-live-dock]` |
| Engine log | `%LOCALAPPDATA%\TikTokLIVEDock\logs\engine.log.YYYY-MM-DD` |
| Settings / broken config | `%LOCALAPPDATA%\TikTokLIVEDock\config.json` (and `config.broken.json`) |
| Update state | `%LOCALAPPDATA%\TikTokLIVEDock\update-status.json`, `updates\install-journal.json` |
| Installed backend info | `%ProgramData%\obs-studio\plugins\tiktok-live-dock\install-info.ini` (or portable folder `install.json`) |
| OBS install location | Usually `C:\Program Files\obs-studio`; installer reads the OBS uninstall registry key |

Before sharing logs, remove `engine.token`, `secrets.json`, API keys, private
account names if sensitive, and the per-user pipe name from `runtime.json`.

## 2. The docks do not appear in OBS

- Open **View > Docks** and look for **TikTok LIVE: Statistics**, **Activity**,
  **Alerts**, **Session**, **Settings**. OBS adds plugin docks to this menu;
  docks you have not enabled yet are hidden. On first run only Statistics is
  revealed automatically; enable the others once and OBS remembers them.
- Dock layout persistence depends on OBS's saved `DockState` (in OBS
  `user.ini`). The plugin registers its docks during module load, before OBS
  restores that layout, so shown docks and their positions come back after a
  restart. The OBS log shows what was restored:
  `[tiktok-live-dock] Dock layout after OBS restore: Statistics=shown, Activity=hidden, ...`
  (the first run also logs `First run: revealed the Statistics dock`).
  Resetting the OBS UI layout hides them again until you re-enable them.
- Check the OBS log for plugin module loading. Normal lines:
  `[tiktok-live-dock] module loaded ...`,
  `[tiktok-live-dock] TikTok LIVE Dock plugin 4.0.0 (IPC protocol 1) starting. OBS 32.2.2, engine: ...`,
  `[tiktok-live-dock] Registered 5 docks`.
- If no `[tiktok-live-dock]` lines appear, OBS did not load the DLL. Verify the
  DLL exists at `<OBS>\obs-plugins\64bit\tiktok-live-dock.dll`, that it is the
  x64 Release build matching the OBS version, and that the OBS copy launched
  uses that folder (portable copies can differ). Check **Help > Log Files** for
  "Failed to load module" errors.
- If OBS is 32.2.2 and the plugin was built against a different OBS major/minor
  SDK, rebuild with the matching OBS SDK (`scripts\setup-obs-sdk.ps1`) and
  rebuild. Qt ABI mismatches show as load failures for Qt6 DLLs; OBS ships its
  own Qt runtime, and the plugin must not copy Qt DLLs into OBS.
- Close OBS fully (including tray) before replacing the DLL; Windows locks
  loaded DLLs.

## 3. "Engine offline" / "Timed out connecting to the engine"

- The plugin launches `tld-engine.exe` from the backend folder. Check the
  backend exists (`...\engine\tld-engine.exe`) and is not blocked by
  antivirus/EDR. First launch on a slow disk can take >1.5 s; the plugin logs a
  connect timeout and then retries automatically. If it recovers, the
  Statistics footer changes to `Engine v4.0.0 · IPC connected`.
- Look at the engine log around the same timestamp. Typical startup:
  `starting TikTok LIVE Dock engine version="4.0.0" ...`, `IPC listening ...`,
  `IPC client connected client=obs-plugin`.
- If another engine already owns the pipe, the new engine exits quietly with
  code 3 (single-instance lock). Kill stale `tld-engine.exe` processes or
  restart OBS. A portable and an installed copy can run at the same time only
  if they use different `TLD_PIPE_NAME`/`TLD_DATA_DIR` test overrides.
- If the backend folder was manually copied without the `node` folder, live
  mode reports connector runtime missing while Simulator still works; reinstall
  or copy the complete payload.
- Check permissions: `%LOCALAPPDATA%\TikTokLIVEDock` must be writable by the
  user running OBS. Running OBS elevated while the plugin data belongs to a
  normal user can cause permission errors (the engine falls back to in-memory
  DB if needed).

## 4. Live connector problems

| Message / symptom | Meaning and action |
| --- | --- |
| `user_offline` / "The requested user isn't online" | The account is not currently LIVE. This is the normal response when a streamer is offline; start monitoring when the LIVE begins or leave monitoring on if auto-reconnect is useful. |
| Invalid username | Usernames are 2–24 characters, letters/digits/`_`/`.`; enter without `@` and do not paste a profile URL. Fix in Session/Settings. |
| Rate limited / too many requests | TikTok/Euler Stream is throttling. The engine backs off exponentially; avoid restarting monitoring repeatedly. Consider adding an Euler Stream API key in Settings if you have one. |
| Auth / API key error | The configured optional API key was rejected or a signing service refused. Remove/replace the key in Settings > Connection & API key. Basic operation requires no account or key. |
| Connector runtime not found | The bundled `node.exe` or bridge folder is missing/blocked. Antivirus quarantine is the usual cause; reinstall the plugin. Simulator still works without Node. |
| Connected then disconnects repeatedly | Check the engine log for the classified error (network/rate limit/stream ended). Auto-reconnect keeps retrying with capped backoff; turn it off in Settings if not wanted. TikTok protocol changes upstream can also end sessions; see `docs/UPSTREAM_COMPATIBILITY.md`. |
| No events while LIVE is clearly active | Confirm the LIVE is public and the username is correct; some events (gifts, Fan Club) depend on connector capabilities. Open Activity with filter **All events**; check Settings alert filters only affect the Alerts dock, not Activity/Stats. Extended gift metadata is intentionally disabled (same as legacy). |
| Events appear with `SIM` | You are in **Simulator (test events)** mode. It never contacts TikTok; switch the Session mode to **Live connector** and start monitoring again. |

TikTok LIVE connectivity uses the unofficial
`tiktok-live-connector` webcast protocol. TikTok changes can break it until the
connector is updated and tested; the project pins the connector and does not
auto-upgrade it. See `docs/UPSTREAM_COMPATIBILITY.md`.

## 5. Counters, alerts and sounds

- **Alerts dock shows nothing**: check **Settings > Alerts shown in OBS**; each
  event type has a toggle. Activity always shows all types. Join alerts hide
  after `joinAlertSeconds` (default 5 s) — they are not lost if the Activity
  dock is open.
- **Like milestones**: derived events fire when session likes cross multiples
  of the configured value (default 500). Set it lower to test. They are marked
  as derived, not real TikTok events.
- **No sound**:
  - **Enable sound alerts** is off by default; enable it in Settings.
  - Enable the specific cue (Follow, Gift, Like milestone) and raise volume.
  - Join chime requires both the global switch and **Join chime**.
  - Check the Windows volume mixer for OBS; sounds play in the OBS process.
  - Gift sounds for streakable gifts play only when the streak ends
    (`repeatEnd`), so combo gifts do not spam.
  - Custom files must be uncompressed PCM `.wav`; the Settings note says so.
    Use **Test** next to the cue; errors are logged once in the OBS log.
- **Payout estimate**: coins × configured **Coin value (USD)** (default 0.005).
  It is a rough estimate, not an official TikTok payout figure. Total followers
  shows `—` when TikTok/connector did not provide it (never invented).
- **Activity dock performance**: rows are appended in batches and the table is
  virtualized; if you leave a very long session open, use Clear event history
  in Session or tighten retention. The UI stores only a bounded window.

## 6. Settings/history problems

- **Config unreadable / defaults reset**: `config.json` was invalid JSON or
  had a UTF-8 BOM. The engine moves it to `config.broken.json` and uses defaults.
  Re-enter settings in the Settings dock, or edit `config.json` as UTF-8
  without BOM. Close OBS before editing.
- **API key not accepted**: keys are stored in `secrets.json`; check for
  whitespace/line breaks. Clear and re-save in Settings. Never paste keys into
  issues.
- **Database errors**: close OBS. Back up then rename `tld.db` (and `-wal`/`-shm`
  if present) to start a fresh database; the engine recreates the schema. A
  newer-schema database from a future version is refused (in-memory fallback)
  rather than downgraded. Check free disk space and antivirus locks.
- **History not shrinking**: tightened limits apply when settings are saved and
  at startup/periodic maintenance; there is no immediate "vacuum", so the file
  may stay large until new writes reuse space.
- **Clear buttons do nothing visible**: they ask for confirmation and then
  refresh the tables; check the Settings status label and engine log.

## 7. Update problems

- **"Update check failed: ... 404"** is expected right now: the repository has
  no published update-channel manifest yet (the owner must configure the
  signing key and publish a release; see `docs/RELEASING.md`). The app works
  normally without updates.
- **Signature verification failed / manifest invalid**: the manifest was not
  signed by the embedded release key, was edited, targeted another channel/
  platform, or requires a newer OBS than you run. Nothing is downloaded or
  installed. Do not bypass signature checks; wait for a correctly signed
  release.
- **Update now disabled or deferred**: while OBS is streaming, disruptive
  updates are deferred to **Install on OBS exit** to protect the LIVE. Stop
  streaming first if you really want to restart OBS now.
- **UAC prompt during install**: normal for OBS under Program Files. Approve it
  to let the updater's elevated helper replace the DLL after OBS closes; OBS is
  relaunched unelevated afterward.
- **Install failed and rolled back**: current files were restored from backup.
  Check `%LOCALAPPDATA%\TikTokLIVEDock\updates\install-journal.json`,
  `update-status.json`, and the engine log. Close OBS and run the setup.exe
  manually if needed. The engine/updater also recover interrupted journals on
  next launch.
- **OBS closed but engine remains**: wait a few seconds (parent watch); check
  Task Manager for `tld-engine.exe`. The updater waits for both OBS and loaded
  components before replacing files.

## 8. Uninstall problems

- **"OBS Studio is running"**: close OBS completely (including the tray icon)
  and rerun the uninstaller/script. Neither force-closes OBS.
- **Access denied / file in use**: run the script as Administrator for Program
  Files/ProgramData installs, or use the portable layout with a copied OBS
  folder. Antivirus can also lock `tld-engine.exe`; wait or reboot and retry.
- **Add/Remove Programs entry remains**: portable/manual installs do not have
  one; for installed copies the quick script removes it unless `-KeepRegistry`
  was passed, and the NSIS uninstaller removes it.

## 9. Complete reset

With OBS closed:

1. Run `scripts\uninstall-plugin.ps1 -RemoveUserData` (or uninstall via
   Settings > Apps, then delete `%LOCALAPPDATA%\TikTokLIVEDock`).
2. Reinstall `tiktok-live-dock-<version>-win64-setup.exe`.
3. Start OBS and verify the five docks and `IPC connected` in the Statistics
   footer.

For support requests, include the OBS version, TikTok LIVE Dock version,
connector mode, the relevant OBS log lines with `[tiktok-live-dock]`, and the
engine log excerpt with secrets removed.
