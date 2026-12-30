# Third-party notices

TikTok LIVE Dock v4 is licensed under the ISC License (see `LICENSE`). It uses
the following third-party software. This file is a summary, not legal advice;
the full license texts shipped with the dependencies govern.

## Bundled runtime and sidecar

| Component | Version | License | Role |
| --- | --- | --- | --- |
| [tiktok-live-connector](https://github.com/zerodytrash/TikTok-Live-Connector) | 2.6.0 (pinned) | AGPL-3.0-only | Connects to TikTok LIVE webcast events |
| [Node.js](https://nodejs.org/) | 22.24.0 LTS | MIT-style Node.js license | Runs the isolated connector bridge |
| tiktok-live-connector's transitive npm dependencies | pinned in `engine/connector-bridge/package-lock.json` | See each package | WebSocket, protobuf, HTTP and utility libraries |

The connector bridge is a separate Node.js process. It communicates with the
Rust engine only through stdin/stdout JSON frames. The bridge source is in
`engine/connector-bridge/`. The unmodified connector package and its dependency
licenses are installed from npm. `scripts/package.ps1` copies each installed
production package's license/notice files into `plugin-data/licenses/npm/`.

Three production packages in the locked tree publish their license only in
`package.json` and ship no license file: `@bufbuild/protobuf@2.17.0`
(Apache-2.0 AND BSD-3-Clause), `agent-base@6.0.2` (MIT) and
`https-proxy-agent@5.0.1` (MIT). Their upstream repositories are
`github.com/bufbuild/protobuf-es`, `github.com/TooTallNate/node-agent-base` and
`github.com/TooTallNate/node-https-proxy-agent`; add the license texts if your
distribution review requires them.

`tiktok-live-connector` is licensed under AGPL-3.0-only. If you redistribute a
build of TikTok LIVE Dock, review the AGPL obligations for the sidecar and make
the corresponding source available (the upstream project and the bridge source
are public). This is a licensing question for the project owner; see
`docs/LICENSING.md`.

## Build-time dependencies (not bundled)

| Component | License | Notes |
| --- | --- | --- |
| Qt 6 (Core, Gui, Widgets, Network, Test) | LGPL-3.0 / GPL / commercial | The plugin dynamically links the Qt 6 DLLs that OBS Studio already ships. Qt is not bundled by this installer. |
| OBS Studio headers and import libraries | GPL-2.0-or-later | Used only to build the native plugin; OBS itself is not bundled. |
| Rust crates (Tokio, Serde, Axum not used, rusqlite, reqwest, ed25519-dalek, tracing, zip, etc.) | Mostly MIT OR Apache-2.0; rusqlite bundles SQLite (public domain) | Locked in `engine/Cargo.lock`; not separately listed here. Run `cargo metadata` or `cargo deny` in a release review. |

## Application icon and alert sounds

The icon and built-in WAV alert sounds in `assets/` are original works created
by `scripts/gen_assets.py` and are covered by the project ISC License.
