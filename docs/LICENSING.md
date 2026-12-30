# Licensing notes and owner decisions

This document is an engineering summary, not legal advice. The project owner
should confirm the open items before publishing binaries.

## 1. Project code

- Legacy `README.md` and `package.json` declared **ISC**. No `LICENSE` file or
  GitHub license metadata was found at audit time.
- This repository therefore uses the **ISC License** (`LICENSE`), copyright
  `2026 kyaux0 and TikTok LIVE Dock contributors`, for project code, scripts,
  docs and generated assets.
- Generated icon/sounds from `scripts/gen_assets.py` are original assets under
  the same ISC license.

## 2. Bundled connector sidecar: AGPL-3.0-only

`engine/connector-bridge` depends on
[`tiktok-live-connector`](https://github.com/zerodytrash/TikTok-Live-Connector).
The version pinned here is **2.6.0**; `npm view tiktok-live-connector version
license` reported `2.6.0` / `AGPL-3.0-only` during this build.

What this means in practice:

- The sidecar is a separate Node.js process; its source (`bridge.mjs`,
  `package.json`, lockfile) is in this repository and the upstream library and
  transitive dependencies are installed unmodified from npm.
- When distributing binaries (the NSIS installer, portable zip or update zip),
  the distribution includes `tiktok-live-connector` and its dependency tree in
  `plugin-data/engine/connector-bridge/node_modules`. Their license files are
  included under `plugin-data/licenses/` (assembled by `scripts/package.ps1`).
- AGPL-3.0-only requires that recipients can obtain the corresponding source
  for the AGPL-covered work and that license/notice obligations are met. The
  upstream source is public; this repository's bridge source is public. If the
  project distributes binaries, keep the exact upstream version/source
  available and include the AGPL license text alongside the notices.
- Whether the sidecar forms a "combined work" or a separate program communicating
  at arm's length is a legal question. The architecture deliberately keeps the
  connector in a separate process communicating over stdin/stdout JSON lines,
  with the Rust engine (ISC) independent of the connector library. **The owner
  must confirm that shipping an isolated AGPL sidecar alongside an ISC plugin is
  acceptable for the planned distribution.** If not, the alternatives are to
  license the combined distribution under AGPL-3.0-only (compatible with ISC)
  or replace the sidecar implementation.

## 3. Node.js runtime

- Node.js 22.24.0 `node.exe` is downloaded from nodejs.org with SHA-256
  verification against `SHASUMS256.txt` and bundled in the installer/payload.
- Its license file is included next to `node.exe` and in `plugin-data/licenses/`.
  Node.js is distributed under its MIT-style license with third-party notices.

## 4. Transitive npm dependencies

- `engine/connector-bridge/package-lock.json` pins the full dependency tree.
  `scripts/package.ps1` collects every installed production package's
  `LICENSE*`/`COPYING*`/`NOTICE*` files into `licenses/npm/<package>/` in the
  payload; the top-level `licenses/` also has explicit copies for
  `tiktok-live-connector`, `ws`, Node.js, this project and
  `THIRD_PARTY_NOTICES.md`. Packages that do not ship a license file cannot be
  collected automatically; at the time of writing these are
  `@bufbuild/protobuf@2.17.0` (Apache-2.0 AND BSD-3-Clause),
  `agent-base@6.0.2` (MIT) and `https-proxy-agent@5.0.1` (MIT). Review the
  `licenses/npm/` listing against `package-lock.json` before a public binary
  release and add those texts if needed.
- The tree includes MIT, Apache-2.0, BSD, ISC and similar permissive licenses.
  The CI step `npm audit --omit=dev` checks for known vulnerabilities, not
  license compatibility. A formal `license-checker`/`cargo-deny` review is
  recommended before a public binary release.

## 5. Rust crates and SQLite

- Cargo dependencies are locked in `engine/Cargo.lock`. They are predominantly
  dual MIT OR Apache-2.0 (Tokio, Serde, reqwest/rustls, tracing, ed25519-dalek,
  zip, etc.). `rusqlite` is MIT and bundles SQLite, which is public domain.
- Full license texts for crates are not copied into the payload by
  `package.ps1` (only the project `LICENSE`, `THIRD_PARTY_NOTICES.md` and npm
  license files are). Before distributing binaries, add a crate-license bundle
  (e.g. generated with `cargo about`/`cargo deny`) or include the notices in the
  release. This is a remaining release-owner task.

## 6. Qt, OBS SDK and OBS Studio

- The plugin dynamically links the Qt 6 DLLs shipped with OBS Studio. Qt is not
  bundled by this installer; OBS itself is not bundled. Qt is available under
  LGPL-3.0/GPL/commercial terms; dynamic linking against OBS's Qt 6 runtime is
  the approach used here. Review Qt's LGPL obligations if you later bundle Qt or
  modify it.
- OBS Studio is GPL-2.0-or-later. This project uses OBS public headers and
  import libraries generated from the installed OBS DLLs to build a plugin; it
  does not redistribute OBS headers, libraries or binaries. The plugin is an
  independent module loaded by OBS; ISC is GPL-compatible. The owner should
  keep OBS's license and plugin distribution conventions in mind.
- `scripts/setup-obs-sdk.ps1` downloads OBS source from GitHub for build-time
  headers; that source is not committed to this repository.

## 7. Third-party service terms

- TikTok LIVE connectivity uses an unofficial webcast protocol and is not
  endorsed by TikTok. The project is explicitly unofficial.
- An optional Euler Stream API key is supported through
  `tiktok-live-connector`; using that service is subject to Euler Stream's
  terms and the user's own account. No key or service is required by default,
  and the key is not shipped.

## 8. Owner checklist before publishing binaries

- [ ] Confirm the AGPL sidecar approach (or choose an alternative license /
      connector).
- [ ] Ensure the exact `tiktok-live-connector` source and bridge source are
      publicly available for the released version; include AGPL license text
      in the package.
- [ ] Generate and include a Rust crate license bundle (and confirm npm
      license files are complete after `npm ci --omit=dev`).
- [ ] Confirm ISC project licensing and copyright holder line.
- [ ] Confirm update signing key ownership and that the embedded public key
      matches it (`docs/RELEASING.md`).
- [ ] Optionally add Authenticode signing for setup.exe/uninstaller/binaries.
- [ ] Publish `THIRD_PARTY_NOTICES.md` alongside the repository README (it is
      included in the payload licenses and at the repository root).
