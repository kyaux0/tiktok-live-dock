// End-to-end updater transaction tests using the real tld-updater.exe CLI.
// 1. --apply-elevated installs a staged package into a test OBS/plugin-data tree.
// 2. --recover-only restores an interrupted transaction from its journal.

import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { findUpdaterExe, makeTempDir, safeRemoveDir } from './helpers.mjs';

const updater = findUpdaterExe();
const root = makeTempDir('updater-e2e');
let failed = false;

function write(file, content) {
  mkdirSync(path.dirname(file), { recursive: true });
  writeFileSync(file, content);
}

function run(args) {
  const res = spawnSync(updater, args, { encoding: 'utf8', windowsHide: true });
  if (res.status !== 0) {
    throw new Error(`tld-updater exited ${res.status}\nstdout: ${res.stdout}\nstderr: ${res.stderr}`);
  }
  return res;
}

try {
  const obsRoot = path.join(root, 'obs');
  const pluginData = path.join(root, 'plugin-data');
  const staging = path.join(root, 'staging');
  const backup = path.join(root, 'backup');
  const journal = path.join(root, 'updates', 'install-journal.json');
  const resultFile = path.join(root, 'updates', 'apply-result.json');
  const statusFile = path.join(root, 'status.json');

  // Existing installation.
  write(path.join(obsRoot, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'OLD-DLL-4.0.0');
  write(path.join(pluginData, 'engine', 'tld-engine.exe'), 'OLD-ENGINE-4.0.0');
  write(path.join(pluginData, 'sounds', 'chime.wav'), 'OLD-SOUND');
  write(path.join(pluginData, 'sounds', 'keep-me.wav'), 'USER-SOUND-KEEP');

  // Staged update (must match the updater's allow-list layout).
  write(path.join(staging, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'NEW-DLL-4.0.1');
  write(path.join(staging, 'plugin-data', 'engine', 'tld-engine.exe'), 'NEW-ENGINE-4.0.1');
  write(path.join(staging, 'plugin-data', 'engine', 'connector-bridge', 'bridge.mjs'), '// new bridge\n');
  write(path.join(staging, 'plugin-data', 'sounds', 'chime.wav'), 'NEW-SOUND');
  write(path.join(staging, 'plugin-data', 'version'), '4.0.1\n');

  run([
    '--apply-elevated',
    '--obs-root', obsRoot,
    '--plugin-data-dir', pluginData,
    '--status-file', statusFile,
    '--staging-dir', staging,
    '--backup-root', backup,
    '--journal', journal,
    '--result-file', resultFile,
    '--version', '4.0.1',
  ]);

  assert.equal(readFileSync(path.join(obsRoot, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'utf8'), 'NEW-DLL-4.0.1');
  assert.equal(readFileSync(path.join(pluginData, 'engine', 'tld-engine.exe'), 'utf8'), 'NEW-ENGINE-4.0.1');
  assert.equal(readFileSync(path.join(pluginData, 'engine', 'connector-bridge', 'bridge.mjs'), 'utf8'), '// new bridge\n');
  assert.equal(readFileSync(path.join(pluginData, 'sounds', 'chime.wav'), 'utf8'), 'NEW-SOUND');
  assert.equal(readFileSync(path.join(pluginData, 'sounds', 'keep-me.wav'), 'utf8'), 'USER-SOUND-KEEP');
  assert.equal(readFileSync(path.join(pluginData, 'version'), 'utf8').trim(), '4.0.1');
  assert.ok(!existsSync(journal), 'journal should be removed after a committed transaction');
  const applyResult = JSON.parse(readFileSync(resultFile, 'utf8'));
  assert.equal(applyResult.ok, true);

  // Simulate an interrupted transaction: new bytes are in place, backups exist,
  // and the journal is still present. Recovery must restore the old files and
  // remove files that did not exist before.
  const journal2 = path.join(root, 'updates', 'install-journal-2.json');
  const result2 = path.join(root, 'updates', 'recover-result.json');
  const backup2 = path.join(root, 'backup-interrupted');
  const extraNewFile = path.join(pluginData, 'sounds', 'added-by-update.wav');
  write(path.join(backup2, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'RESTORED-DLL-4.0.0');
  write(path.join(backup2, 'plugin-data', 'engine', 'tld-engine.exe'), 'RESTORED-ENGINE-4.0.0');
  write(path.join(obsRoot, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'HALF-INSTALLED-DLL');
  write(path.join(pluginData, 'engine', 'tld-engine.exe'), 'HALF-INSTALLED-ENGINE');
  write(extraNewFile, 'NEW-FILE-FROM-INTERRUPTED-UPDATE');
  write(journal2, JSON.stringify({
    version: '4.0.2',
    entries: [
      {
        dest: path.join(obsRoot, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'),
        backup: path.join(backup2, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'),
        existed: true,
      },
      {
        dest: path.join(pluginData, 'engine', 'tld-engine.exe'),
        backup: path.join(backup2, 'plugin-data', 'engine', 'tld-engine.exe'),
        existed: true,
      },
      {
        dest: extraNewFile,
        backup: path.join(backup2, 'plugin-data', 'sounds', 'added-by-update.wav'),
        existed: false,
      },
    ],
  }, null, 2));

  run([
    '--recover-only',
    '--recover-journal', journal2,
    '--result-file', result2,
    '--obs-root', obsRoot,
    '--plugin-data-dir', pluginData,
    '--status-file', statusFile,
  ]);

  assert.equal(readFileSync(path.join(obsRoot, 'obs-plugins', '64bit', 'tiktok-live-dock.dll'), 'utf8'), 'RESTORED-DLL-4.0.0');
  assert.equal(readFileSync(path.join(pluginData, 'engine', 'tld-engine.exe'), 'utf8'), 'RESTORED-ENGINE-4.0.0');
  assert.ok(!existsSync(extraNewFile), 'file added by the interrupted update must be removed by rollback');
  assert.ok(!existsSync(journal2), 'recovery journal should be removed after rollback');
  assert.equal(JSON.parse(readFileSync(result2, 'utf8')).ok, true);

  console.log('PASS updater-e2e: transactional apply and journaled CLI rollback');
} catch (err) {
  failed = true;
  console.error('FAIL updater-e2e:', err.message);
} finally {
  safeRemoveDir(root);
}
process.exitCode = failed ? 1 : 0;
