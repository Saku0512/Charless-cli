import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test, type TestContext } from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';
import { checkSource } from '../src/check';

async function fixture(t: TestContext, commands: readonly string[]): Promise<{ cli: string; cwdFile: string }> {
  const directory = await fs.mkdtemp(join(tmpdir(), 'charless-cli-fixture-'));
  t.after(() => fs.rm(directory, { recursive: true, force: true }));
  const cli = join(directory, 'fixture CLI');
  const cwdFile = join(directory, 'check-directory');
  await fs.writeFile(cli, [
    '#!/bin/sh',
    'fixture_dir=${0%/*}',
    'printf "%s" "$PWD" > "$fixture_dir/check-directory"',
    ...commands,
    '',
  ].join('\n'), { mode: 0o700 });
  return { cli, cwdFile };
}

test('旧CLIと予期しない出力を構文検査の失敗として返す', { skip: process.platform === 'win32' }, async (t) => {
  const cases = [
    { commands: ['printf "10020000\\n" >&2', 'exit 1'], error: /10020000.*v1\.1\.0/ },
    { commands: ['printf "unexpected\\n"'], error: /予期しない出力/ },
    { commands: ['printf "unexpected\\n" >&2'], error: /予期しない出力/ },
  ];
  for (const { commands, error } of cases) {
    const { cli, cwdFile } = await fixture(t, commands);
    await assert.rejects(checkSource(cli, '020200', new AbortController().signal), error);
    await assert.rejects(fs.access(await fs.readFile(cwdFile, 'utf8')), { code: 'ENOENT' });
  }
});

test('構文検査のタイムアウト後に一時ディレクトリを削除する',
  { skip: process.platform === 'win32', timeout: 12000 }, async (t) => {
    const { cli, cwdFile } = await fixture(t, ['exec sleep 60']);
    await assert.rejects(checkSource(cli, '020200', new AbortController().signal), /時間内に終了しませんでした/);
    await assert.rejects(fs.access(await fs.readFile(cwdFile, 'utf8')), { code: 'ENOENT' });
  });

test('検査開始前にキャンセルされたら一時ディレクトリを作らない', async (t) => {
  const mkdir = t.mock.method(fs, 'mkdtemp', async () => assert.fail('A check directory was created'));
  const controller = new AbortController();
  controller.abort();
  await assert.rejects(checkSource('', '020200', controller.signal), { name: 'AbortError' });
  assert.equal(mkdir.mock.callCount(), 0);
});

test('実行中の構文検査をキャンセルして一時ディレクトリを削除する',
  { skip: process.platform === 'win32', timeout: 12000 }, async (t) => {
    const { cli, cwdFile } = await fixture(t, ['exec sleep 60']);
    const controller = new AbortController();
    const cancelled = assert.rejects(checkSource(cli, '020200', controller.signal), { name: 'AbortError' });
    let cwd: string | undefined;
    try {
      const deadline = Date.now() + 4000;
      while (!cwd && Date.now() < deadline) {
        try {
          cwd = await fs.readFile(cwdFile, 'utf8');
        } catch (error) {
          if (typeof error !== 'object' || error === null || !('code' in error) || error.code !== 'ENOENT') throw error;
        }
        if (!cwd) await delay(20);
      }
      assert(cwd, 'The CLI did not start before cancellation');
      await fs.access(join(cwd, 'buffer.63'));
    } finally {
      controller.abort();
      await cancelled;
    }
    await assert.rejects(fs.access(cwd), { code: 'ENOENT' });
  });
