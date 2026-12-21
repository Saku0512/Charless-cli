// Exercise actual Vite bundle discovery, not a hand-crafted inventory.
// Run after npm run build has generated the Wasm and static site.
import assert from 'node:assert/strict';
import { existsSync, readFileSync, renameSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('..', import.meta.url));
const fromRoot = (path) => fileURLToPath(new URL('../' + path, import.meta.url));
const notice = fromRoot('build/THIRD-PARTY-NOTICES.txt');
const license = fromRoot('node_modules/clsx/license');
const moved = license + '.notices-test-backup';
const read = (path) => readFileSync(path, 'utf8');
function checkNotices() {
  const contents = read(notice);
  assert.ok(contents.startsWith(read(fromRoot('../LICENSE'))), 'project license omitted');
  for (const [pkg, path] of [
    ['@fontsource-variable/inter', 'LICENSE'],
    ['@fontsource-variable/jetbrains-mono', 'LICENSE'],
    ['clsx', 'license'],
    ['devalue', 'LICENSE'],
  ]) {
    assert.ok(
      contents.includes('\n\n' + pkg + '\n\n' + read(fromRoot('node_modules/' + pkg + '/' + path))),
      'Missing bundled notice: ' + pkg,
    );
  }
}
function vite() {
  const run = spawnSync(process.execPath, [fromRoot('node_modules/vite/bin/vite.js'), 'build'], {
    cwd, encoding: 'utf8', timeout: 120000, maxBuffer: 4 * 1024 * 1024,
  });
  if (run.error) throw run.error;
  return { status: run.status, output: run.stdout + run.stderr };
}
checkNotices();
assert.ok(!existsSync(moved), 'unexpected stale license backup');
renameSync(license, moved);
try {
  const result = vite();
  assert.notEqual(result.status, 0, 'build accepted an unlicensed bundled dependency');
  assert.match(result.output, /Missing license for clsx\b/, result.output);
} finally {
  renameSync(moved, license);
}
// Keep the final artifact and SvelteKit build output usable by subsequent
// browser tests, and prove removing the obstruction restores a valid build.
const result = vite();
assert.equal(result.status, 0, result.output);
checkNotices();
console.log('Actual bundle notices and missing-license guard passed');
