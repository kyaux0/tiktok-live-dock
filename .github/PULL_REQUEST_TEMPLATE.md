## What changed

<!-- Briefly describe the change and why it is needed. -->

## Checklist

- [ ] `python scripts/check_versions.py` passes (run it if any version changed).
- [ ] Rust tests pass: `cargo test --workspace --locked` in `engine/`.
- [ ] Bridge tests pass: `npm test` in `engine/connector-bridge/`.
- [ ] Qt tests pass: `ctest -C Release --output-on-failure` in the plugin build folder.
- [ ] End-to-end tests pass: `tests/integration/engine-e2e.mjs`, `engine-reconnect-e2e.mjs`, `updater-e2e.mjs`.
- [ ] I updated `docs/IMPLEMENTATION_STATUS.md`, `CHANGELOG.md` or other docs when behavior changed.
- [ ] No passwords, cookies, API keys, tokens, build outputs or temporary files are included.

## Testing notes

<!-- State exactly what you ran. If something was not tested (for example a real TikTok LIVE session), say so. -->
