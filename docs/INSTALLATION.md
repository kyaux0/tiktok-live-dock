# Installation, upgrades and uninstallation

## 1. Requirements

- Windows 10 or 11 x64.
- OBS Studio 31.0.0 or newer (tested with **OBS Studio 32.2.2**; the installer
  detects the OBS installation folder automatically).
- Administrator approval for a normal per-machine install (the plugin goes into
  OBS's plugins folder and backend files into ProgramData).
- No Node.js, Rust, Qt SDK, compiler or terminal commands are needed for end
  users; the installer bundles Node.js 22.24.0.

Disk footprint after install is roughly 180 MB (Node runtime ~84 MB plus the
engine, updater, connector modules, sounds and plugin DLL). The portable and
update archives are smaller because Node is compressed or excluded.

## 2. Normal install (setup.exe)

1. Close OBS Studio. Setup refuses to run while `obs64.exe` is running and
   never closes it for you.
2. Run `tiktok-live-dock-<version>-win64-setup.exe` and approve the UAC prompt.
3. Setup detects OBS from the registry (`DisplayIcon`/`UninstallString`) or the
   default `C:\Program Files\obs-studio`, verifies `bin\64bit\obs64.exe` exists,
   and offers the install location page. It then:
   - installs `obs-plugins\64bit\tiktok-live-dock.dll` into OBS;
   - installs the backend into `%ProgramData%\obs-studio\plugins\tiktok-live-dock\`
     (engine, updater, Node runtime, connector bridge and production
     `node_modules`, built-in sounds, licenses, `version`, `install-info.ini`);
   - registers an uninstaller under Windows Settings > Apps and in the backend
     folder (`uninstall.exe`).
4. Start OBS Studio. Open **View > Docks > TikTok LIVE: Session**, **Statistics**,
   **Activity**, **Alerts**, **Settings**. On first run the Statistics dock is
   shown automatically.
5. In **Session**, enter the TikTok username (no `@`), keep **Live connector**,
   and click **Start monitoring**. The plugin starts the engine if needed and
   shows connection progress. No TikTok password or login is requested.

If OBS is installed in a non-standard folder and is not detected, create a
portable install or use `scripts\install-plugin.ps1 -ObsRoot "<path>"` from an
elevated PowerShell. Setup shows a clear error if `obs64.exe` is missing at the
chosen folder.

### What persists when you reopen OBS Studio

| Item | Stored in | Survives OBS restart / reboot |
| --- | --- | --- |
| Plugin DLL | `<OBS>\obs-plugins\64bit\tiktok-live-dock.dll` | Yes; OBS loads it at every start |
| Backend (engine, Node runtime, bridge, sounds) | `%ProgramData%\obs-studio\plugins\tiktok-live-dock\` | Yes; setup leaves it installed |
| Visible TikTok docks and their positions | OBS `user.ini` (`[BasicWindow] DockState`, written by OBS on exit) | Yes; the plugin adds its docks during module load, before OBS restores that layout |
| Settings, optional API key, session and event history, logs | `%LOCALAPPDATA%\TikTokLIVEDock\` | Yes; per Windows user |
| Uninstall entry | Windows Settings > Apps | Yes, until you uninstall |

On the first run after installation only the Statistics dock is revealed.
Enable the other TikTok docks once from **View > Docks**; OBS saves the layout
when it exits and restores the same docks and positions on later starts. If a
dock is missing later, enable it again from **View > Docks**. Resetting the OBS
UI layout resets which docks are shown; the plugin logs
`Dock layout after OBS restore: Statistics=shown, ...` at startup so you can
check what OBS restored (see `docs/TROUBLESHOOTING.md`).

### Silent install / uninstall (advanced)

The NSIS installer supports `/S` (silent, uses auto-detected OBS) and `/D=<dir>`
(install destination override where supported by NSIS). The uninstaller
supports `/S`. The non-admin test build (`dist\test\...-test-setup.exe`) is a
separate compile with `/DTLD_TEST_INSTALL`: it installs into
`%TLD_TEST_OBS_DIR%` and uses `%TLD_TEST_PLUGIN_DATA_DIR%` (temp paths) so CI
and the benchmark/validation scripts never touch the real OBS or ProgramData.
See `tests/integration/installer-e2e.ps1` for the exact flow.

## 3. Portable zip (manual install)

`dist\tiktok-live-dock-<version>-win64-portable.zip` contains:

```text
obs-plugins/64bit/tiktok-live-dock.dll
plugin-data/
  engine/{tld-engine.exe, tld-updater.exe, node/node.exe, connector-bridge/...}
  sounds/{chime.wav, pop.wav, coin.wav}
  licenses/...
  version
```

- **Portable layout**: backend next to the DLL at
  `<OBS>\obs-plugins\64bit\tiktok-live-dock\`. The plugin checks ProgramData
  first, then this relative directory. Install it with:

  ```powershell
  .\scripts\install-plugin.ps1 -ObsRoot "C:\path\to\OBS-copy" -PayloadDir "C:\path\to\payload" -Portable
  ```

- For a copied/portable OBS folder no admin rights are needed. For the real OBS
  installation, Program Files still requires elevation to write the DLL, while
  ProgramData layout is the normal choice without `-Portable`.
- The portable zip itself is not a self-installing package; use the setup.exe
  for ordinary users.

## 4. Upgrades and automatic updates

1. When OBS starts and the plugin connects, the engine checks for an update
   asynchronously (when **Check automatically** is on; it never blocks OBS
   startup).
2. If a newer compatible version exists, an in-OBS notice and the update banner
   in the Statistics dock show the version and release notes. **Settings >
   Updates** has **Check now**, channel (Stable/Beta), notification toggles and
   the install actions.
3. Choose:
   - **Install on OBS exit** — the updater downloads and verifies the package
     in the background and installs it after OBS exits (the normal,
     non-disruptive path; also the only path while OBS is streaming).
   - **Update now** — available only when OBS is not streaming. The updater
     downloads/verifies, asks OBS to close, installs, and relaunches OBS.
   - **Later** — nothing is installed; you can check again later.
4. Before any file is replaced, the package is verified against the Ed25519
   manifest signature and the SHA-256/size in the signed manifest. The updater
   extracts to staging, backs up the old files, applies the install as a
   journaled transaction, re-checks hashes, and rolls back automatically on
   failure. If the install directory is protected (Program Files), Windows
   prompts for elevation for the apply step; OBS is relaunched without
   elevation.
5. **LIVE protection**: while OBS reports streaming active, disruptive
   "Update now" is deferred to install on exit. OBS is never unexpectedly
   closed or updated during a LIVE.

**Current status of the official channel**: the update framework is in place,
but the repository has only the embedded public key and no published
`update-channel` release yet. Until the owner configures the signing secret
and publishes signed manifests, checks fail cleanly (the app keeps working;
the error appears in Settings/notice when checked manually). See
`docs/RELEASING.md`.

## 5. Quick uninstall for testing and development

OBS keeps the plugin DLL locked while it runs, so close OBS first. Then use
whichever path matches how the plugin was installed.

### A. NSIS uninstaller

- Windows **Settings > Apps > TikTok LIVE Dock > Uninstall**; or
- `%ProgramData%\obs-studio\plugins\tiktok-live-dock\uninstall.exe`; or
- silent: `"%ProgramData%\obs-studio\plugins\tiktok-live-dock\uninstall.exe" /S`.

The uninstaller refuses to run while OBS is open (no force-close), stops any
remaining engine belonging to the installation, removes the DLL, removes the
backend folder and Add/Remove Programs entry. Saved settings/history in
`%LOCALAPPDATA%\TikTokLIVEDock` are kept by default.

### B. Quick script (recommended for repeated test cycles)

From the repository root (or any path, pointing at the scripts folder):

```powershell
# Auto-detect OBS and the layout (ProgramData or portable), refuse if OBS runs
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1

# Double-click wrapper
scripts\uninstall-plugin.cmd

# Target a copied OBS folder used for portable testing
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 `
  -ObsRoot "C:\Users\me\AppData\Local\Temp\my-obs-copy"

# Explicit backend folder (when auto-detection cannot know)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 `
  -ObsRoot "C:\Program Files\obs-studio" `
  -PluginDataDir "C:\ProgramData\obs-studio\plugins\tiktok-live-dock"

# Also remove saved settings, history and logs (irreversible)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 -RemoveUserData

# Keep user data but remove Add/Remove Programs registration (tests)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1 -KeepRegistry
```

Script behaviour:

1. Refuses to run while any `obs64.exe` is running; OBS is never closed for
   you. (Exit code is non-zero with a clear message.)
2. Stops `tld-engine.exe` processes whose executable belongs to the selected
   backend folder (not unrelated processes).
3. Removes `tiktok-live-dock.dll` from `<ObsRoot>\obs-plugins\64bit\`.
4. Removes the backend folder (portable: `<ObsRoot>\obs-plugins\64bit\tiktok-live-dock`;
   production: `%ProgramData%\obs-studio\plugins\tiktok-live-dock`). Portable
   layout is detected from the backend folder; production is the default.
5. Removes the Add/Remove Programs registration when present (skip with
   `-KeepRegistry`).
6. Removes `%LOCALAPPDATA%\TikTokLIVEDock` only when `-RemoveUserData` is
   passed. Useful flags: `-KeepPluginData` (leave backend files, remove only
   DLL/registration), `-PluginDataDir` (explicit backend path).

The script requires write access to the DLL/backend folders; run PowerShell as
Administrator for a real Program Files/ProgramData install. For portable
copies under your user profile, no admin is needed.

### C. Manual removal

Close OBS, delete `tiktok-live-dock.dll` from `<OBS>\obs-plugins\64bit`, delete
`%ProgramData%\obs-studio\plugins\tiktok-live-dock` (or the portable backend
folder), and optionally delete `%LOCALAPPDATA%\TikTokLIVEDock`. Remove the
"TikTok LIVE Dock" entry in Settings > Apps if it remains.

## 6. What uninstall keeps and removes

| Item | Removed by NSIS uninstall | Removed by quick script | With `-RemoveUserData` |
| --- | --- | --- | --- |
| OBS plugin DLL | Yes | Yes | Yes |
| Backend (ProgramData or portable) | Yes | Yes (unless `-KeepPluginData`) | Yes |
| Start-menu/Settings > Apps registration | Yes | Yes (unless `-KeepRegistry`) | Yes |
| `%LOCALAPPDATA%\TikTokLIVEDock` (settings, DB, logs) | No | No | Yes |
| OBS's own config/dock layout | No | No | No |
| Running OBS process | Never closed | Never closed | Never closed |

## 7. First-run checklist

- `View > Docks` lists five **TikTok LIVE:** entries.
- Statistics footer shows `Engine v4.0.0 · IPC connected` and
  `live connector runtime found` (bridge available).
- With **Simulator** mode and a valid username, Start monitoring shows `SIM`
  rows and rising counters without contacting TikTok.
- With **Live connector**, an offline/nonexistent user produces a classified
  message such as "user is offline" rather than a crash; an active LIVE shows
  `CONNECTED` and real events.
