<div align="center">

# TikTok LIVE Dock

### Your TikTok LIVE stream, right inside OBS Studio.

No browser source. No local web server. No external dashboard.

[![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-0078D6?style=for-the-badge&logo=windows&logoColor=white)](#-requirements)
[![OBS Studio](https://img.shields.io/badge/OBS%20Studio-31.0%2B-302E31?style=for-the-badge&logo=obsstudio&logoColor=white)](#-requirements)
[![Version](https://img.shields.io/badge/version-4.0.0%20RC-FF6B35?style=for-the-badge)](#-whats-new-in-v4)
[![License](https://img.shields.io/badge/license-ISC-22C55E?style=for-the-badge)](LICENSE)

**[Install](#-install-in-2-minutes) · [Features](#-five-docks-one-plugin) · [Docs](#-documentation)**

</div>

<img width="1917" height="1078" alt="image" src="https://github.com/user-attachments/assets/7640a7df-77d2-46d0-8c21-9cce021b1ba1" />


---

## 👀 What is this?

**TikTok LIVE Dock** is a native OBS Studio plugin that shows your TikTok LIVE activity in real time. You get viewers, likes, gifts, coins, follows, shares, comments, and more — all in clean docks inside OBS.

It replaces the old browser dashboard with five fast Qt docks and a small Rust engine.

- 🖥️ **Native Qt docks** — no Electron, no WebView2, no extra window.
- ⚡ **Light on your PC** — about 12 MB RAM and 0.1% CPU at idle.
- 🧩 **Easy install** — run one setup file. Node.js is bundled. No manual setup.
- 🔐 **Safe by design** — no open network ports, no TikTok password, no cookies.
- 📊 **Real data** — live events, simulator events, and estimates are clearly labeled.

> [!NOTE]
> Unofficial community project. Not affiliated with, endorsed by, or sponsored by TikTok.

---

## 🚀 Install in 2 minutes

1. **Close OBS Studio.**
2. **Download** `tiktok-live-dock-4.0.0-win64-setup.exe` from the [Releases](../../releases) page.
3. **Run the installer** and approve the Windows prompt.
4. **Start OBS Studio.** The Statistics dock opens on first run.
5. **Open more docks** from **View → Docks → TikTok LIVE: Session**, then **Statistics**, **Activity**, **Alerts**, and **Settings**.
6. **In Session**, type your TikTok username (no `@`), keep **Live connector**, and click **Start monitoring**.

That's it. No TikTok login. No Node.js install. No configuration files. OBS remembers your dock layout after you close it.

> [!TIP]
> Want to try it without a live stream? Choose **Simulator (test events)** in **Session** and click **Start monitoring**. Every test event is marked `SIM`.

> [!WARNING]
> The installer is not Authenticode-signed yet. Windows SmartScreen may show an "unknown publisher" warning.

---

## 🧩 Five docks, one plugin

| Dock | What it shows |
| --- | --- |
| 📈 **Statistics** | Viewers, likes, followers, gifts, estimated payout, session time, top gifters, and the update banner. |
| 💬 **Activity**   | A live feed of chat, gifts, follows, joins, shares, Fan Club, milestones, and system events. Filter by type. |
| 🔔 **Alerts**     | Big event cards for follows, gifts, and milestones. Joins hide automatically. |
| 🎛️ **Session**    | Username, live or simulator mode, Start/Stop, connection details, session history, and data controls. |
| ⚙️ **Settings**   | Sound cues, alert options, retention, API key, updates, log level, and save/revert. |

---

## ✨ What's new in v4

- **Five native docks** — Statistics, Activity, Alerts, Session, Settings.
- **SQLite history** — sessions and events are saved with a size limit you control.
- **Top gifters** — see who supports you most in each session.
- **Simulator mode** — test every event type, sound, and alert with no live stream.
- **Sound alerts** — built-in sounds plus your own WAV files. Streak gifts chime once at streak end.
- **Signed auto-updates** — Ed25519 signature, SHA-256 check, backup and rollback. Updates wait while you are live.
- **Easy uninstall** — remove it from **Windows Settings → Apps**, or run `scripts/uninstall-plugin.ps1`.

<details>
<summary><b>Full feature list</b></summary>

- Real-time chat, gifts (with streaks), likes, joins, follows, shares, Fan Club, and room stats.
- Automatic reconnect with backoff.
- Deduplication of repeated message IDs.
- Estimated payout with a configurable coin value.
- Dark compact theme, status pills, and `SIM` markers.
- Optional Euler Stream API key, stored in a separate `secrets.json`.
- Diagnostics and logs for troubleshooting.
- Bounded event history and retention controls.
- Portable zip for manual installs with `scripts/install-plugin.ps1`.

</details>

---

## 📦 What is in the release

| File | Use |
| --- | --- |
| `tiktok-live-dock-4.0.0-win64-setup.exe` | Normal installer for Windows x64. Detects OBS Studio and bundles Node.js 22.24.0. |
| `tiktok-live-dock-4.0.0-win64-portable.zip` | Same files for manual or copied-OBS installs. Not self-installing. |
| `tiktok-live-dock-4.0.0-win64-update.zip` | Slim package for the in-app updater. Do not run it directly. |
| `SHA256SUMS.txt` | SHA-256 checksums for the three files above. |

Check a download in PowerShell:

```powershell
Get-FileHash .\tiktok-live-dock-4.0.0-win64-setup.exe -Algorithm SHA256
Get-Content .\SHA256SUMS.txt
```

---

## 🖥️ Requirements

- **Windows 10 or 11, 64-bit**
- **OBS Studio 31.0.0 or newer** (tested with 32.2.2)
- **About 180 MB of disk space** after install
- **Administrator approval** for the normal install

---

## 🧠 How it works

```text
OBS Studio
└── Native Qt plugin (five docks)
        │  Windows named pipe (token-protected, local only)
        ▼
    Rust engine (tld-engine.exe)
        │  JSON over stdin/stdout
        ▼
    Node.js sidecar → tiktok-live-connector → TikTok LIVE
```

The plugin only draws the docks and plays sounds. The engine owns state, statistics, history, settings, and updates. It starts with OBS and exits with OBS. No network port is opened on your PC.

Read more in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## 🗂️ Where your data lives

| Item | Location |
| --- | --- |
| Plugin DLL | `<OBS>\obs-plugins\64bit\tiktok-live-dock.dll` |
| Backend (normal install) | `%ProgramData%\obs-studio\plugins\tiktok-live-dock\` |
| Backend (portable) | `<OBS>\obs-plugins\64bit\tiktok-live-dock\` |
| Settings, history, logs | `%LOCALAPPDATA%\TikTokLIVEDock\` |

---

## 🧹 Uninstall

- Open **Windows Settings → Apps → TikTok LIVE Dock → Uninstall**.
- Or run `%ProgramData%\obs-studio\plugins\tiktok-live-dock\uninstall.exe`.
- The uninstaller asks whether to keep your settings and history.

For fast test cycles:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\uninstall-plugin.ps1
```

Add `-RemoveUserData` to also delete settings and history.

---

## 🔐 Automatic updates

The update system is built and tested: signature checks, tamper rejection, checksum checks, staged install, backup, rollback, and recovery.

**Not active yet:** no official signed update channel is published. Update checks fail cleanly until the owner configures `TLD_RELEASE_SIGNING_KEY` and publishes a signed manifest. See [docs/RELEASING.md](docs/RELEASING.md).

---

## ⚠️ Release candidate status

Version **4.0.0** is a release candidate.

**Verified:**

- Rust, bridge, Qt, engine, updater, installer test build, and portable OBS load tests.
- Five docks registered and dock layout restored after an OBS restart in a local test.

See [docs/IMPLEMENTATION_STATUS.md](docs/IMPLEMENTATION_STATUS.md) for details.

---

## 🚧 Known limitations

- Windows x64 only. Linux and macOS are not supported.
- TikTok connectivity is unofficial and depends on `tiktok-live-connector` (AGPL-3.0-only). See [docs/LICENSING.md](docs/LICENSING.md).
- Estimated payout is not an official TikTok figure.
- Extended gift metadata is disabled.
- Installer and binaries are not Authenticode-signed yet.

---

## 🛠️ Build from source

You need Windows x64, Visual Studio 2022 Build Tools, Rust 1.80+, CMake 3.22+, Node.js 22+, Qt 6.8.3, OBS Studio with the matching SDK, and NSIS 3.

```powershell
# Install OBS SDK headers and libraries (one time)
.\scripts\setup-obs-sdk.ps1 -ObsRoot "C:\Program Files\obs-studio"

# Build and run unit tests
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"

# Run end-to-end tests
node tests\integration\engine-e2e.mjs
node tests\integration\engine-reconnect-e2e.mjs
node tests\integration\updater-e2e.mjs
.\tests\integration\installer-e2e.ps1

# Package archives and installers
.\scripts\package.ps1
.\scripts\build-installer.ps1
```

Full steps are in [docs/BUILDING.md](docs/BUILDING.md).

---

## 📚 Documentation

| Guide | What it covers |
| --- | --- |
| [Installation](docs/INSTALLATION.md) | Install, portable mode, and uninstall |
| [Configuration](docs/CONFIGURATION.md) | Every setting and retention rule |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | Common problems and diagnostics |
| [Architecture](docs/ARCHITECTURE.md) | How the plugin, engine, and sidecar work |
| [Testing](docs/TESTING.md) | Unit, integration, and performance tests |
| [Performance report](docs/PERFORMANCE_REPORT.md) | Benchmarks and raw results |
| [Implementation status](docs/IMPLEMENTATION_STATUS.md) | Verified, simulated, and unverified items |
| [Licensing](docs/LICENSING.md) | Third-party licenses and AGPL notes |
| [Upstream compatibility](docs/UPSTREAM_COMPATIBILITY.md) | Connector updates and protocol changes |
| [Releasing](docs/RELEASING.md) | Build, sign, and publish a release |
| [Changelog](CHANGELOG.md) | All changes by version |

---

## 🤝 Contributing and security

- Read [CONTRIBUTING.md](CONTRIBUTING.md) before you open a pull request.
- Report security issues as described in [SECURITY.md](SECURITY.md).
- Use the issue templates for bug reports and feature requests.

---

<div align="center">

### Ready to try it?

**[⬇️ Download the latest release](../../releases)**

Made with Rust, Qt 6, and OBS Studio.

</div>
