import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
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

test('SIGTERM を無視する CLI もタイムアウトとキャンセルで終了させる',
  { skip: process.platform === 'win32', timeout: 18000 }, async (t) => {
    for (const cancel of [false, true]) {
      const { cli, cwdFile } = await fixture(t, [
        "trap '' TERM",
        'printf "%s" "$$" > "$fixture_dir/pid"',
        'exec sleep 7',
      ]);
      const controller = new AbortController();
      const before = Date.now();
      const result = checkSource(cli, '020200', controller.signal);
      // Install the rejection handler immediately; the assertion runs after
      // the child has notified us that its TERM handler is ready.
      const rejection = assert.rejects(result, cancel ? { name: 'AbortError' } : /時間内に終了しませんでした/);
      void rejection.catch(() => {});
      let pid: number | undefined;
      try {
        const deadline = Date.now() + 4000;
        while (!pid && Date.now() < deadline) {
          try { pid = Number(await fs.readFile(join(cli, '..', 'pid'), 'utf8')); }
          catch (error) {
            if (typeof error !== 'object' || error === null || !('code' in error) || error.code !== 'ENOENT') throw error;
            await delay(20);
          }
        }
        assert(pid && Number.isSafeInteger(pid), 'The CLI did not start');
        if (cancel) controller.abort();
        await rejection;
        assert(Date.now() - before < (cancel ? 5000 : 6500), 'CLI shutdown exceeded its deadline');
        // execFile reports an abort before its child necessarily exits.
        const stoppedBy = Date.now() + 1000;
        for (;;) {
          try { process.kill(pid, 0); }
          catch (error) {
            assert.equal((error as NodeJS.ErrnoException).code, 'ESRCH');
            pid = undefined;
            break;
          }
          assert(Date.now() < stoppedBy, 'The cancelled CLI is still alive');
          await delay(20);
        }
        await assert.rejects(fs.access(await fs.readFile(cwdFile, 'utf8')), { code: 'ENOENT' });
      } finally {
        controller.abort();
        if (pid) {
          try { process.kill(pid, 'SIGKILL'); } catch { /* already exited */ }
        }
        await rejection.catch(() => {});
      }
    }
  });

for (const earlyExit of [false, true]) for (const cancel of [true, false]) {
  test(`ラッパーが${earlyExit ? '先に終了し' : '待機し'}ても子プロセスを${cancel ? 'キャンセル' : 'タイムアウト'}で終了させる`,
    { skip: process.platform === 'win32', timeout: 14000 }, async (t) => {
      const { cli } = await fixture(t, [
        'sleep 60 &',
        'printf "%s" "$!" > "$fixture_dir/child-pid"',
        earlyExit ? 'exit 0' : 'wait',
      ]);
      const unrelated = spawn('sleep', ['60'], { stdio: 'ignore' });
      t.after(() => unrelated.kill('SIGKILL'));
      const controller = new AbortController();
      const rejection = assert.rejects(checkSource(cli, '020200', controller.signal),
        cancel ? { name: 'AbortError' } : /時間内に終了しませんでした/);
      void rejection.catch(() => {});
      let pid: number | undefined;
      try {
        const deadline = Date.now() + 4000;
        while (!pid && Date.now() < deadline) {
          try { pid = Number(await fs.readFile(join(cli, '..', 'child-pid'), 'utf8')); }
          catch (error) {
            if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
            await delay(20);
          }
        }
        assert(pid && Number.isSafeInteger(pid), 'The wrapper did not launch its child');
        assert.equal(unrelated.exitCode, null);
        if (cancel) controller.abort();
        await rejection;
        const stoppedBy = Date.now() + 1000;
        // A killed orphan may remain a zombie until its new parent reaps
        // it. It is no longer executing if ps shows Z or no such process.
        for (;;) {
          let running: boolean;
          try {
            running = !execFileSync('ps', ['-p', String(pid), '-o', 'stat='], { encoding: 'utf8' }).trim().startsWith('Z');
          } catch (error) {
            if ((error as { status?: number }).status !== 1) throw error;
            running = false;
          }
          if (!running) { pid = undefined; break; }
          assert(Date.now() < stoppedBy, 'The wrapper child is still executing');
          await delay(20);
        }
        assert(unrelated.pid);
        process.kill(unrelated.pid, 0);
      } finally {
        controller.abort();
        if (pid) {
          try { process.kill(pid, 'SIGKILL'); } catch { /* already exited */ }
        }
        await rejection.catch(() => {});
      }
    });
}
