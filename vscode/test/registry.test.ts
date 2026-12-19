import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { test } from 'node:test';

test('公開 npm 依存パッケージの取得先は公式レジストリであり integrity が固定されている', () => {
  const lock = JSON.parse(readFileSync(resolve(__dirname, '../../package-lock.json'), 'utf8')) as {
    packages: Record<string, { resolved?: string; integrity?: string }>;
  };
  for (const [name, entry] of Object.entries(lock.packages)) {
    if (!name) continue;
    assert(entry.resolved, name);
    const url = new URL(entry.resolved);
    assert.equal(url.origin, 'https://registry.npmjs.org', name);
    assert(entry.integrity?.startsWith('sha512-'), name);
  }
});
