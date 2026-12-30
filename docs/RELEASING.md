# Releasing (maintainer guide)

This repository is prepared to become the official repository root. Publishing
it (creating the GitHub repo, pushing, tagging, configuring secrets) is the
project owner's job; the tooling here builds, tests, signs manifests and
creates GitHub Releases only when run in the owner's GitHub repository.

## 1. Version locations

`python scripts/check_versions.py` must report `Version check OK` and is run
by `build-all.ps1` and CI. The version comes from `VERSION` and must match:

- `engine/Cargo.toml` → `[workspace.package] version` (all crates inherit via
  `version.workspace = true`)
- `obs-plugin/CMakeLists.txt` → `project(... VERSION ...)`
- `obs-plugin/src/version.h` → `TLD_PLUGIN_VERSION`
- `engine/connector-bridge/package.json` → `version`
- `engine/connector-bridge/package-lock.json` → top-level `version` and
  `packages[""].version` (run `npm version <ver> --no-git-tag-version` in that
  folder or edit both fields)

Also update:

- `docs/release-notes/<version>.md` (used as GitHub Release notes by the
  workflow; falls back to a short default if missing)
- `CHANGELOG.md`
- docs where behavior/numbers changed (e.g. `docs/IMPLEMENTATION_STATUS.md`,
  `docs/PERFORMANCE_REPORT.md`).

The Android-style suffix rules: `VERSION` accepts `X.Y.Z` or `X.Y.Z-suffix`.
A version containing a hyphen is treated as a **beta** channel by the release
workflow; `X.Y.Z` is stable.

## 2. Release signing key (one-time owner setup)

The updater trusts exactly one embedded Ed25519 public key in
`engine/crates/tld-update-core/src/lib.rs`:

```rust
pub const RELEASE_PUBLIC_KEY_B64: &str = "maoPLJDID/H9uNZyWty/e1BLrOHwQn5i1bjIVR85F7w=";
```

The matching private key is **not** in this repository (by design). The owner
must either:

- **A. Already own the matching private key** (generated when the public key
  was created on the owner's machine). Store its file content as the GitHub
  Actions secret `TLD_RELEASE_SIGNING_KEY` in the repository settings. The
  release workflow writes the secret to a temp file and passes it to
  `tld-release-tool sign-manifest`; both `TLD-ED25519-PRIVATE-v1:<base64>` and
  raw base64 are accepted. Never commit the key or paste it into an issue/chat.
- **B. Generate a new key pair** (rotates the trust root):
  1. Build the release tool: `cd engine && cargo build --release --locked -p tld-release-tool`.
  2. Run `.\target\release\tld-release-tool.exe keygen --out "C:\secure\tld-release-key.txt"`
     (outside the repo; keep the file offline/backed up).
  3. Copy the printed public key into `RELEASE_PUBLIC_KEY_B64` in
     `engine/crates/tld-update-core/src/lib.rs` (and, if you add a new key id
     scheme, update `RELEASE_KEY_ID`). Rebuild and test.
  4. Add the private key file contents as the repository secret
     `TLD_RELEASE_SIGNING_KEY`.
  5. **Rotation caveat**: existing installs trust the old embedded key. To
     migrate them, publish one release signed with the **old** key that
     embeds the new public key; then switch signing to the new key for later
     releases. If there are no existing installs yet (current state), rotation
     is free.

The workflow's signing step fails the release if the signed manifest does not
verify against the embedded public key (`tld-release-tool verify-manifest`),
so a mismatched secret cannot publish a manifest.

Optional but recommended: Authenticode-sign `setup.exe` and binaries in a
future workflow. Update manifests use Ed25519 independently of Authenticode.

## 3. Local pre-release verification

```powershell
python scripts\check_versions.py
.\scripts\build-all.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
node tests\integration\engine-e2e.mjs
node tests\integration\engine-reconnect-e2e.mjs
node tests\integration\updater-e2e.mjs
.\scripts\package.ps1
.\scripts\build-installer.ps1
.\tests\integration\installer-e2e.ps1
```

Additional release gates that require the owner's environment (cannot be
completed in this offline build environment):

1. **Real TikTok LIVE smoke test** on a test account/stream: chat, gift
   (including streak end), like, follow, join, share, Fan Club, room stats,
   stream end, reconnect after network drop, sound alerts, Activity/Alerts
   filtering, session history. Record the connector version and date.
2. Run a signed update against a real GitHub pre-release using the owner's
   key (or a staging repository with a test key), both "Install on OBS exit"
   and "Update now" while not streaming, and confirm "Update now" is deferred
   while OBS is streaming.
3. Test the production installer on a clean Windows VM without dev tools:
   detect OBS, install, load docks, uninstall via Settings > Apps, verify user
   data choice. UAC path for Program Files updates should be exercised too.
4. Confirm the AGPL sidecar and license decisions in `docs/LICENSING.md`, and
   include crate license texts before public binary distribution if required.

## 4. Tagging and the release workflow

`.github/workflows/release.yml` runs on:

- **Push of a version tag `v*`** (for example `git tag v4.0.0 && git push origin v4.0.0`).
  It checks out the tag, verifies the version in `VERSION`, uses channel
  `stable` unless the version string contains `-` (then `beta`), builds, runs
  all tests and installer tests, packages, builds installers, signs the update
  manifest if `TLD_RELEASE_SIGNING_KEY` is set, creates/updates the GitHub
  Release for the tag with setup.exe, portable zip, update zip and
  `SHA256SUMS.txt`, and (when signed) publishes the manifest to the rolling
  `update-channel` release.
- **Manual `workflow_dispatch`**: inputs `version` (must equal `VERSION`),
  `channel` (`stable`/`beta`), and `publish_update_channel` (default false).
  Useful for rebuilding assets or publishing a manifest without a new tag.
  Note the manifest's package URL points at the tag release asset; the tag
  release must exist and contain the update zip before clients can download.

Workflow steps relevant to updates:

1. `tld-release-tool sign-manifest --key <temp secret> --version <v> --channel <ch>
   --package-url https://github.com/kyaux0/tiktok-live-dock/releases/download/v<v>/tiktok-live-dock-<v>-win64-update.zip
   --package-size <bytes> --package-file <update.zip> --notes-file <notes>
   --min-obs 31.0.0 --components engine=<v>,obsPlugin=<v>,connectorBridge=<v>
   --out dist/update-channel/<channel>.json`
2. `tld-release-tool verify-manifest --manifest ...` against the embedded key.
3. `gh release create v<v> ...` (or upload with `--clobber` if it exists);
   beta channel adds `--prerelease`.
4. Create the `update-channel` release if missing and upload
   `dist/update-channel/<channel>.json` with `--clobber`.

Clients read
`https://github.com/kyaux0/tiktok-live-dock/releases/download/update-channel/<channel>.json`.
Do not edit published channel manifests by hand; always publish through the
workflow (or `tld-release-tool` + `gh release upload --clobber` if doing an
emergency signed hotfix).

The manifest records `applicationVersion`, `components`, `channel`,
`minObsVersion`, `platform: windows`, `architecture: x64`, `mandatory`,
`publishedAt`, `notes`, package URL/size/SHA-256 and signature. `--mandatory`
is supported by the signing tool but not exposed as a workflow input; add an
input if you need mandatory updates. Mandatory updates still respect OBS
streaming protection (deferred until OBS exit) — they are not forced mid-LIVE.

## 5. Signing manually (emergency/local)

```powershell
engine\target\release\tld-release-tool.exe sign-manifest `
  --key "C:\secure\tld-release-key.txt" `
  --version 4.0.1 --channel stable `
  --package-url "https://github.com/kyaux0/tiktok-live-dock/releases/download/v4.0.1/tiktok-live-dock-4.0.1-win64-update.zip" `
  --package-size <bytes> --package-file dist\tiktok-live-dock-4.0.1-win64-update.zip `
  --notes-file docs\release-notes\4.0.1.md --min-obs 31.0.0 `
  --components "engine=4.0.1,obsPlugin=4.0.1,connectorBridge=4.0.1" `
  --out dist\update-channel\stable.json
engine\target\release\tld-release-tool.exe verify-manifest --manifest dist\update-channel\stable.json
```

Never test with the real private key in the repository or CI logs. The
integration test uses a test key in a temp folder and a localhost HTTP server;
the updater has no built-in bypass for production key checks.

## 6. After publishing

- Verify the GitHub Actions run passed all jobs and uploaded the expected
  artifacts; download `SHA256SUMS.txt` and confirm hashes.
- Verify the release page is not prerelease for stable, and the
  `update-channel` release contains the new manifest.
- Install the published setup.exe on a clean machine and confirm the Statistics
  footer shows the new version and `IPC connected`.
- If the connector `tiktok-live-connector` changed, complete the upstream
  checklist in `docs/UPSTREAM_COMPATIBILITY.md` before announcing production
  readiness.

## 7. Repository publication and first release (owner)

This folder has no `.git` history from the legacy repo and no remote. Build
outputs (`dist/`, `engine/target/`, `obs-plugin/build/`, `**/node_modules/`,
`*.log`) are git-ignored; never commit them.

### 7.1 Create the repository and push

1. On GitHub, create an empty repository (no README, license or `.gitignore`).
   The update URLs in the code and workflow point to
   `https://github.com/kyaux0/tiktok-live-dock`. If your owner name or
   repository name is different, update the URL first:
   - `engine/crates/tld-engine/src/config.rs` (`DEFAULT_MANIFEST_BASE_URL`)
   - `obs-plugin/src/version.h` (`TLD_DEFAULT_MANIFEST_BASE_URL`)
   - `.github/workflows/release.yml` (package URL and issue-template links)
   - `engine/Cargo.toml` (`repository`), `.github/ISSUE_TEMPLATE/config.yml`,
     `SECURITY.md`, and docs links, then rebuild and re-test.
2. From the `tiktok-live-dock-v4.0` folder:

```powershell
git init -b main
git config user.name "<your GitHub name>"
git config user.email "<your GitHub email>"
git add .
git status                       # check: no dist/, node_modules/, target/, build/
git commit -m "Initial public release: TikTok LIVE Dock 4.0.0"
git remote add origin https://github.com/kyaux0/tiktok-live-dock.git
git push -u origin main
```

3. On GitHub, confirm the repository description, ISC license detection,
   branch protection for `main`, and required CI check. Watch the first `CI`
   workflow run (`.github/workflows/ci.yml`); it has not run on GitHub before.

### 7.2 Publish the release

`VERSION` is `4.0.0`, so the tag must be `v4.0.0` (the release workflow rejects
any other tag). Two paths exist:

- **Release workflow (tag push)**: `git tag v4.0.0 && git push origin v4.0.0`.
  Actions rebuilds, tests, packages, creates the GitHub Release and uploads
  `setup.exe`, `portable.zip`, `update.zip` and `SHA256SUMS.txt`. With
  `TLD_RELEASE_SIGNING_KEY` configured it also signs the manifest and publishes
  the rolling `update-channel` release. Expect about 50 minutes. The workflow
  has not run on GitHub before; check the run log if a step fails.
- **Manual release from verified local artifacts**: create a Release in the
  GitHub UI with tag `v4.0.0`, title `TikTok LIVE Dock 4.0.0`, paste
  `docs/release-notes/4.0.0.md`, and upload these four files from `dist/`:
  `tiktok-live-dock-4.0.0-win64-setup.exe`,
  `tiktok-live-dock-4.0.0-win64-portable.zip`,
  `tiktok-live-dock-4.0.0-win64-update.zip`, `SHA256SUMS.txt`. Do not upload
  `dist/test/*-test-setup.exe`, `dist/payload/` or `dist/update-channel/`.
  Note: creating the tag through the UI also triggers the Release workflow,
  which rebuilds and replaces the assets with `--clobber` if it succeeds; if
  you want the manual files to stay, publish the release while Actions is
  disabled or accept the workflow re-upload.

After publishing, check that `SHA256SUMS.txt` lists all three binaries and
that a fresh download of `setup.exe` matches its hash. Do not force-push over
any legacy repository until the new tree is verified.
