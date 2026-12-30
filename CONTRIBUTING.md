# Contributing

Thanks for helping improve TikTok LIVE Dock. This project is an unofficial
community companion for OBS Studio; contributions must keep it reliable,
lightweight and honest about what works.

## Before you start

- Read `docs/ARCHITECTURE.md`, `docs/TECHNOLOGY_DECISIONS.md` and
  `docs/IMPLEMENTATION_STATUS.md`.
- Search existing issues and pull requests first.
- For security problems, follow `SECURITY.md` (do not open a public issue).
- For large features or dependency changes, open an issue to agree on the
  approach before writing a lot of code. Small fixes can go straight to a PR.

## Development setup

Follow `docs/BUILDING.md` to build from a fresh clone:

```powershell
.\scripts\setup-obs-sdk.ps1 -ObsRoot "C:\Program Files\obs-studio"
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
```

`build-all.ps1` runs the version check, Rust build/tests, bridge install/tests,
CMake build and CTest. End-to-end tests are listed in `docs/TESTING.md`.

## What we expect in a pull request

- Keep the change focused and explain **why** it is needed.
- Add or update tests for logic you change (Rust unit tests, bridge tests, Qt
  tests, or integration tests depending on the layer).
- Run the smallest relevant checks locally and state exactly what you ran. If
  something was not tested (especially a real TikTok LIVE smoke test), say so
  in the PR. Never claim an unexecuted check passed.
- Keep simulated data clearly labelled. Do not make simulated events look like
  real TikTok events, and do not hard-code fake performance numbers.
- Do not add a dependency without a reason. Prefer the standard library, an
  existing dependency, or a small focused module. Explain license and
  maintenance impact in the PR.
- Do not commit build outputs (`dist/`, `target/`, `obs-plugin/build/`,
  `node_modules/`) or secrets. `.gitignore` covers the usual paths, but check
  `git status` before committing.
- Update `CHANGELOG.md` for user-visible changes and
  `docs/IMPLEMENTATION_STATUS.md` when a previously unverified or unimplemented
  item changes state. Update `docs/` for behavior, configuration, IPC, update
  or install changes.

## Code style

- **Rust**: `cargo fmt --all -- --check` and `cargo test --workspace --locked`
  in `engine/`. Keep async work non-blocking; never hold a `std::sync::Mutex`
  across `.await`. The IPC protocol and manifests are versioned; add fields in
  a backward-compatible way or bump the protocol/schema and document it.
- **C++/Qt**: C++17, Qt 6 Widgets, no QML/WebEngine/Electron. Follow the
  existing file/namespace style (`tld::`), use Qt signals from `AppState`
  rather than cross-thread widget access, update only changed widgets and keep
  event appends batched. Avoid blocking calls on the UI thread. Keep the dark
  theme and compact layouts usable at ~290–320 px dock width. Builds use
  `/W3 /utf-8 /permissive-`.
- **Node bridge**: keep `bridge.mjs` small and adapter-only. It may flatten and
  classify connector events, but normalization, statistics, persistence and
  retry policy belong in the Rust engine. Never log the API key. Add a test in
  `test/bridge.test.mjs` for new flatteners or error classes.
- **PowerShell/Python scripts**: use PowerShell 5.1-compatible syntax (the
  Windows built-in if present), `$ErrorActionPreference = "Stop"`, temp folders
  under `%TEMP%`, and never touch the real OBS/ProgramData in tests. Python
  scripts must be standard library only where practical.

## Connector and dependency updates

`tiktok-live-connector` is pinned exactly (`2.6.0`). Do not bump it as part of
an unrelated PR. A connector upgrade PR must include:

1. Why the update is needed and what changed upstream (including license).
2. Updated `package-lock.json` from `npm install` in `engine/connector-bridge`.
3. Passing bridge tests, Rust tests and simulator/integration tests.
4. A real LIVE smoke test on a test account (chat, gifts, likes, follows,
   joins, shares, Fan Club, stream end, reconnect) or an explicit statement
   that it was not possible. Unverified protocol updates must not be described
   as production-ready.
5. Updates to `docs/UPSTREAM_COMPATIBILITY.md` and `THIRD_PARTY_NOTICES.md`
   if licenses or versions changed.

The scheduled `upstream-watch` workflow only opens an issue when npm has a
newer connector version; it never ships it automatically.

## Licensing of contributions

By contributing you agree that your contributions are licensed under the
project's ISC License (`LICENSE`). Do not paste code from incompatible
projects. The connector sidecar is AGPL-3.0-only; see `docs/LICENSING.md`. If
you add a dependency, check its license and note it in `THIRD_PARTY_NOTICES.md`
if it is bundled.

## Commit and PR hygiene

- Use clear commit messages describing the change; small, self-contained
  commits are easiest to review.
- Fill in `.github/PULL_REQUEST_TEMPLATE.md`, including the testing notes.
- Do not force-push over review feedback without explanation; do not merge your
  own dependency/protocol changes without the checks above.
- Be respectful and constructive. Harassment or discriminatory behavior is not
  tolerated. Report conduct concerns privately to the maintainer.
