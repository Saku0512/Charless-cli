import { test, expect, type Page } from '@playwright/test';
import { readFile } from 'node:fs/promises';

import type { VmExports } from '../src/lib/vm';

declare global {
  interface Window {
    isTauri: boolean;
    wasmCacheModes: RequestCache[];
    calls: [string, unknown][];
    discard?: boolean;
    __TAURI_INTERNALS__: {
      invoke(cmd: string, args: { saveAs?: boolean }): Promise<unknown>;
    };
  }
}

const run = (page: Page) => page.getByRole('button', { name: '実行', exact: true }).click();
const output = (page: Page) => page.locator('pre');
const status = (page: Page) => page.locator('.status');
const debug = (page: Page) => page.getByRole('button', { name: 'デバッグ開始', exact: true }).click();
const debugButton = (page: Page, name: string) => page.getByRole('button', { name, exact: true });
const location = (page: Page) => page.locator('[data-current-instruction]');
async function sample(page: Page, name: string) {
  await page.locator('summary').click();
  await page.getByRole('button', { name }).click();
}
async function edit(page: Page, text: string) {
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+a');
  await page.keyboard.insertText(text);
}
async function open(page: Page, source: string) {
  await page.locator('input[type=file]').setInputFiles({
    name: '例 1.63',
    mimeType: 'text/plain',
    buffer: Buffer.from(source),
  });
  await expect(page.locator('.editor h2')).toHaveText('例 1.63');
}

test.beforeEach(async ({ page }) => {
  await page.addInitScript(() => Object.defineProperty(window, 'showSaveFilePicker', { value: undefined }));
  await page.goto('./');
  await expect(output(page)).toHaveText('Hello, World!');
  await expect(status(page)).toContainText('正常終了');
});

async function sampleSource(name: string) {
  return readFile(new URL('../../tests/' + name, import.meta.url), 'utf8');
}

test('the introductory examples match the CLI sources byte for byte', async () => {
  for (const [doc, name] of [
    ['README.md', '001.63'],
    ['docs/usage.md', '002.63'],
  ]) {
    const markdown = await readFile(new URL('../../' + doc, import.meta.url), 'utf8');
    expect(markdown).toContain('```text\n' + (await sampleSource(name)) + '```');
  }
});

test('sample downloads and output match the CLI examples', async ({ page }) => {
  for (const [name, stdin, expected] of [
    ['001.63', '', 'Hello, World!\n'],
    ['002.63', '', '2\n'],
    ['003.63', '', '42\n'],
    ['004.63', '265 265', '1\n'],
    ['005.63', '39 3', '42\n'],
    ['006.63', '', '42\n'],
    ['007.63', '39 3', '42\n'],
  ]) {
    await sample(page, name);
    await expect(page.locator('.editor h2')).toHaveText(name);
    await expect(page.getByLabel('標準入力')).toHaveValue(stdin);
    await run(page);
    await expect(status(page)).toContainText('正常終了');
    expect(await output(page).textContent()).toBe(expected);
    const download = page.waitForEvent('download');
    await page.getByTitle('保存', { exact: true }).click();
    const saved = await download;
    expect(saved.suggestedFilename()).toBe(name);
    expect(await readFile(await saved.path(), 'utf8')).toBe(await sampleSource(name));
  }
});

test('samples, 64-bit heap addresses and large integers run locally', async ({ page, baseURL }) => {
  if (!baseURL) throw new Error('Missing Playwright base URL');
  const unexpected: string[] = [];
  page.on('request', (request) => {
    const localWorker = request.url().startsWith('blob:' + new URL(baseURL).origin + '/');
    if ((!localWorker && !request.url().startsWith(baseURL)) || request.method() !== 'GET')
      unexpected.push(request.url());
  });
  await expect(page.locator('.syntax-op').first()).toHaveText('010');
  await expect(page.locator('.syntax-separator').first()).toHaveText('200');
  await expect(page.locator('.syntax-value').first()).toHaveText('2723101310831083111244232');
  await sample(page, '007.63');
  await expect(page.locator('.syntax-comment').first()).toContainText('900200');
  await run(page);
  await expect(output(page)).toHaveText('42');
  await page.getByLabel('標準入力').fill('9'.repeat(1200) + ' 1');
  await run(page);
  await expect(output(page)).toHaveText('1' + '0'.repeat(1200));
  await sample(page, 'ヒープ');
  await run(page);
  await expect(output(page)).toHaveText('42');
  expect(unexpected).toEqual([]);
});

test('editing, shortcut, input pause and resume preserve VM state', async ({ page }) => {
  await edit(page, '101200101200600200020200');
  await page.getByLabel('標準入力').fill('37');
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+Enter');
  await expect(status(page)).toContainText('入力待ち');
  await expect(page.locator('.cm-line')).toHaveCount(1);
  await page.getByLabel('追加入力').fill('5');
  await page.getByLabel('追加入力').press('Enter');
  await expect(output(page)).toHaveText('42');
  await page.getByLabel('標準入力').fill('37 x');
  await run(page);
  await expect(page.getByRole('alert')).toContainText('61011017');
});

test('stdout clipboard contains only the displayed output, even when execution subsequently fails', async ({ page, context }) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  await edit(page, '010200265200020200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  expect(await output(page).textContent()).toBe('A');
  await expect(page.getByRole('alert')).toContainText('500202013');
  await page.getByTitle('出力をコピー', { exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('A');
  await page.getByRole('button', { name: '診断をコピー', exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('500202013');
  // Both actions remain available and independent.
  await page.getByTitle('出力をコピー', { exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('A');
});

test('error-only results have no stdout to copy and expose a separate numeric diagnosis', async ({ page, context }) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  await edit(page, '020200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  await expect(output(page)).toBeEmpty();
  await expect(page.getByTitle('出力をコピー', { exact: true })).toBeDisabled();
  await page.getByRole('button', { name: '診断をコピー', exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('50020201');
});

test('copying scrolled output preserves every displayed byte of ASCII text', async ({ page, context }) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  await page.setViewportSize({ width: 420, height: 700 });
  const expected = 'A'.repeat(4096);
  const program = '010200' + '265'.repeat(expected.length) + '200';
  await open(page, program + '020200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  const consoleView = page.locator('.console');
  expect(await consoleView.evaluate((el) => el.scrollHeight > el.clientHeight)).toBe(true);
  await page.getByTitle('出力をコピー', { exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe(expected);
  await page.getByRole('button', { name: '診断をコピー', exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('5002020' + (program.length + 1));
});

test('normal stdout copy preserves its trailing newline and source copy stays independent', async ({ page, context }) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write']);
  await expect(page.getByRole('button', { name: '診断をコピー', exact: true })).toHaveCount(0);
  await page.getByTitle('出力をコピー', { exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe('Hello, World!\n');
  await page.getByTitle('コードをコピー', { exact: true }).click();
  await expect.poll(() => page.evaluate(() => navigator.clipboard.readText())).toBe(await sampleSource('001.63'));
});

test('stopping a loop resets variables, output and heap', async ({ page }) => {
  await edit(page, '5002009901200510200990020001020026520070020099038200');
  await run(page);
  await expect(output(page)).toHaveText('A');
  await page.getByRole('button', { name: '停止', exact: true }).click();
  await expect(status(page)).toContainText('停止');
  await edit(page, '5112009900200020200');
  await run(page);
  await expect(output(page)).toHaveText('0');
});

test('UTF-8 and original line endings survive import, edits, diagnostics and save', async ({
  page,
}) => {
  const prefix = '900200 例あ😀\r\n900200 コメント\n';
  const source = prefix + '020200';
  await open(page, source);
  await run(page);
  await expect(page.getByRole('alert')).toContainText('5002020' + (Buffer.byteLength(prefix) + 1));
  await expect(page.locator('.fault-line')).toHaveText('020200');
  await page.getByRole('button', { name: /バイト目/ }).click();
  await page.keyboard.insertText('5002009901200');
  await run(page);
  await expect(output(page)).toHaveText('1');
  const download = page.waitForEvent('download');
  await page.getByTitle('保存').click();
  const saved = await download;
  expect(saved.suggestedFilename()).toBe('例 1.63');
  expect(await readFile(await saved.path(), 'utf8')).toBe(prefix + '5002009901200020200');
});

test('syntax errors prevent partial execution, including unreachable code', async ({ page }) => {
  await edit(page, '010200265200000200020');
  await run(page);
  await expect(page.getByRole('alert')).toContainText('320002022');
  await expect(page.getByRole('alert')).toContainText('区切り');
  await expect(output(page)).toBeEmpty();
  await expect(page.locator('.fault-line')).toHaveCount(1);
});

test('mobile layout allows opening examples, running and debugging', async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 780 });
  await sample(page, '加算');
  await run(page);
  await expect(output(page)).toHaveText('42');
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(360);
  await debug(page);
  await expect(location(page)).toContainText('次の命令 101');
  expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(360);
});

test('encoded bytes and a second waiting instruction use independent input', async ({ page }) => {
  await edit(page, '100200040200102200030200');
  await run(page);
  await expect(status(page)).toContainText('入力待ち');
  await page.getByLabel('追加入力').fill('265');
  await page.getByLabel('追加入力').press('Enter');
  await expect(output(page)).toHaveText('A');
  await expect(status(page)).toContainText('入力待ち');
  await page.getByLabel('追加入力').fill('266267');
  await page.getByLabel('追加入力').press('Enter');
  await expect(output(page)).toHaveText('ABC');
  await expect(status(page)).toContainText('正常終了');
});

test('interactive input preserves pasted line separators and can be replayed verbatim', async ({ page }) => {
  await edit(page, '101200101200600200020200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'waiting');
  const reply = page.getByLabel('追加入力');
  await reply.fill('39\n3');
  await expect(reply).toHaveValue('39\n3');
  await reply.press('Enter');
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  expect(await output(page).textContent()).toBe('42\n');
  await expect(page.getByLabel('標準入力')).toHaveValue('39\n3');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  expect(await output(page).textContent()).toBe('42\n');
});

test('Shift+Enter enters a new interactive input line without submitting', async ({ page }) => {
  await edit(page, '101200101200600200020200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'waiting');
  const reply = page.getByLabel('追加入力');
  await reply.fill('39');
  await reply.press('End');
  await reply.press('Shift+Enter');
  await expect(status(page)).toHaveAttribute('data-status', 'waiting');
  await expect(reply).toHaveValue('39\n');
  await reply.press('3');
  await reply.press('Enter');
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  expect(await output(page).textContent()).toBe('42\n');
});

test('interactive input uses the same ASCII whitespace rules and error as initial stdin', async ({ page }) => {
  await edit(page, '101200020200');
  await page.getByLabel('標準入力').fill('\u00a0');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  await expect(page.getByRole('alert')).toContainText('61011011');
  await page.getByLabel('標準入力').clear();
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'waiting');
  const reply = page.getByLabel('追加入力');
  const send = page.getByTitle('送信');
  await reply.fill(' \t\n');
  await expect(send).toBeDisabled();
  await reply.fill('\u00a0');
  await expect(send).toBeEnabled();
  await reply.press('Enter');
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  await expect(page.getByRole('alert')).toContainText('61011011');
  await expect(page.getByLabel('標準入力')).toHaveValue('\u00a0');
});

test('debugger maps exact UTF-8 ranges and only sets breakpoints on opcodes', async ({ page }) => {
  const prefix = '901200 123 日本語😀 901200\r\n';
  const push = '5002009901200';
  await open(page, prefix + push + '020200000200');
  await debug(page);
  const start = Buffer.byteLength(prefix) + 1;
  await expect(location(page)).toContainText(`500 ・${start}〜${start + 12} バイト目`);
  expect((await page.locator('.execution-range').allTextContents()).join('')).toBe(push);
  await expect(output(page)).toBeEmpty();
  const editor = page.locator('.cm-content');
  await editor.getByText('日本語', { exact: false }).click();
  await editor.locator('.syntax-value').click();
  await expect(editor.locator('.breakpoint-mark')).toHaveCount(0);
  await editor.locator('.debug-op').filter({ hasText: /^020$/ }).click();
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('ブレークポイントで停止');
  await expect(location(page)).toContainText(`020 ・${start + 13}〜${start + 18} バイト目`);
  await expect(output(page)).toBeEmpty();
  await debugButton(page, '1ステップ').click();
  await expect(location(page)).toContainText('次の命令 000');
  await expect(output(page)).toHaveText('1');
  await debugButton(page, '1ステップ').click();
  await expect(status(page)).toContainText('正常終了');
  await expect(location(page)).toContainText('終了命令 000');
  await debugButton(page, '先頭から再実行').click();
  await expect(location(page)).toContainText('次の命令 500');
  await expect(output(page)).toBeEmpty();
  await editor.locator('.debug-op').filter({ hasText: /^020$/ }).click();
  await expect(editor.locator('.breakpoint-mark')).toHaveCount(0);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
});

test('counters stops again on backward jumps and steps through the taken forward branch', async ({ page }) => {
  await open(page, await sampleSource('005.63'));
  await page.getByLabel('標準入力').fill('39 3');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 101');
  await page.locator('.debug-op').filter({ hasText: /^701$/ }).click();
  for (const n of [3, 2, 1, 0]) {
    await debugButton(page, '続行').click();
    await expect(status(page)).toContainText('ブレークポイントで停止');
    await expect(location(page)).toContainText('次の命令 701');
    await expect(page.locator('.debug-location')).toContainText(`スタック 1 件・先頭 ${n}`);
  }
  await debugButton(page, '1ステップ').click();
  await expect(location(page)).toContainText('511 ・180〜192 バイト目');
  await debugButton(page, '続行').click();
  await expect(output(page)).toHaveText('42');
  await expect(status(page)).toContainText('正常終了');
});

test('step through an input wait and inspect implicit HALT', async ({ page }) => {
  await open(page, '101200020200');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 101');
  await expect(debugButton(page, '1ステップ')).toBeFocused();
  await debugButton(page, '1ステップ').click();
  await expect(status(page)).toContainText('入力待ち');
  await page.getByLabel('追加入力').fill('42');
  await page.getByLabel('追加入力').press('Enter');
  await expect(status(page)).toContainText('一時停止中');
  await expect(location(page)).toContainText('次の命令 020');
  await expect(output(page)).toBeEmpty();
  await debugButton(page, '1ステップ').click();
  await expect(output(page)).toHaveText('42');
  await expect(location(page)).toContainText('暗黙の HALT');
  await expect(page.locator('.debug-op')).toHaveCount(2);
  await debugButton(page, '1ステップ').click();
  await expect(status(page)).toContainText('正常終了');
});

test('continuing from a breakpoint on an input instruction skips it once', async ({ page }) => {
  await open(page, '101200020200');
  await debug(page);
  await page.locator('.debug-op').filter({ hasText: /^101$/ }).click();
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('ブレークポイントで停止');
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('入力待ち');
  await page.getByLabel('追加入力').fill('42');
  await page.getByLabel('追加入力').press('Enter');
  await expect(status(page)).toContainText('正常終了');
  await expect(output(page)).toHaveText('42');
});

test('pause a running jump loop, stop it, and invalidate positions on edit', async ({ page }) => {
  await open(page, '7002009900200');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 700');
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('実行中');
  await debugButton(page, '一時停止').click();
  await expect(status(page)).toContainText('一時停止中');
  await expect(location(page)).toContainText('次の命令 700');
  await page.locator('.cm-content').focus();
  await page.keyboard.press('Home');
  const toggle = debugButton(page, 'カーソル位置のブレークポイント');
  await toggle.focus();
  await page.keyboard.press('Space');
  await expect(toggle).toHaveAttribute('aria-pressed', 'true');
  await expect(page.locator('.breakpoint-mark')).toHaveCount(1);
  await debugButton(page, '停止').click();
  await expect(status(page)).toHaveText('停止');
  await expect(location(page)).toHaveCount(0);
  await debugButton(page, '先頭から再実行').click();
  await expect(page.locator('.breakpoint-mark')).toHaveCount(1);
  await page.locator('.debug-op').click();
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('実行中');
  await edit(page, '210200');
  await expect(status(page)).toHaveText('待機中');
  await expect(page.locator('.breakpoint-mark')).toHaveCount(0);
  await debug(page);
  await expect(location(page)).toContainText('次の命令 210');
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
});

test('debugger preserves the divide-by-zero instruction and stack on error', async ({ page }) => {
  await open(page, '50020099072005002009900200603200');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 500');
  await debugButton(page, '続行').click();
  await expect(page.getByRole('alert')).toContainText('660360327');
  await expect(location(page)).toContainText('失敗した命令 603 ・27〜32 バイト目');
  await expect(page.locator('.debug-location')).toContainText('スタック 2 件・先頭 0');
  await expect(page.locator('.execution-range').first()).toBeVisible();
});

test('desktop runs offline and keeps the right document across native dialog cancellation', async ({
  page,
}) => {
  await page.addInitScript(() => {
    window.isTauri = true;
    window.calls = [];
    window.__TAURI_INTERNALS__ = {
      async invoke(cmd, args) {
        window.calls.push([cmd, args]);
        if (cmd === 'open_document') return ['例.63', '000200'];
        if (cmd === 'discard_changes') return !!window.discard;
        if (cmd === 'save_document') return args.saveAs ? 'コピー.63' : '例.63';
      },
    };
  });
  await page.reload();
  const calls = () => page.evaluate(() => window.calls);
  await expect.poll(calls).toContainEqual(['sample_finished', { ok: true }]);
  await debug(page);
  await expect(location(page)).toContainText('次の命令 010');
  await tab(page, '変数');
  await expect(values(page).first()).toHaveText('0');
  await debugButton(page, '続行').click();
  await expect(output(page)).toHaveText('Hello, World!');
  await page.keyboard.press('ControlOrMeta+s');
  await expect.poll(calls).toContainEqual([
    'save_document',
    { sampleName: '001.63', saveAs: true, source: await sampleSource('001.63') },
  ]);
  await page.keyboard.press('ControlOrMeta+o');
  await expect(page.locator('.editor h2')).toHaveText('例.63');
  await edit(page, '210200');
  await expect.poll(calls).toContainEqual(['dirty', { value: true }]);
  await page.keyboard.press('ControlOrMeta+n');
  await expect.poll(calls).toContainEqual(['discard_changes', {}]);
  await expect(page.locator('.cm-content')).toHaveText('210200');
  await page.keyboard.press('ControlOrMeta+s');
  await expect.poll(calls).toContainEqual(['save_document', { source: '210200', saveAs: false }]);
  await page.keyboard.press('ControlOrMeta+Shift+s');
  await expect(page.locator('.editor h2')).toHaveText('コピー.63');
  await edit(page, '101200');
  await page.evaluate(() => (window.discard = true));
  await page.keyboard.press('ControlOrMeta+n');
  await expect(page.locator('.editor h2')).toHaveText('untitled.63');
  await page.keyboard.press('ControlOrMeta+s');
  await expect.poll(calls).toContainEqual(['save_document', { source: '', saveAs: true }]);
});

const values = (page: Page) => page.locator('.inspector dd');
const tab = async (page: Page, name: string) => {
  const button = page.locator('.inspector').getByRole('button', { name, exact: true });
  await button.click();
  await expect(button).toHaveAttribute('aria-pressed', 'true');
};

async function step(page: Page) {
  await expect(debugButton(page, '1ステップ')).toHaveAttribute('aria-disabled', 'false');
  await debugButton(page, '1ステップ').click();
  await expect(status(page)).toContainText('一時停止中');
}

test('stack is top-first after push, binary arithmetic and pop', async ({ page }) => {
  await open(page, '5002009907200 5002009903200 601200 5002009902200 501200 020200');
  await debug(page);
  await expect(page.locator('.inspector')).toContainText('スタックは空');
  await step(page);
  await expect(values(page)).toHaveText(['7']);
  await step(page);
  await expect(values(page)).toHaveText(['3', '7']);
  await expect(page.locator('.inspector .changed dd')).toHaveText(['3']);
  await expect(page.locator('.inspector dt').first()).toContainText('先頭');
  await step(page);
  await expect(values(page)).toHaveText(['4']);
  await step(page);
  await expect(values(page)).toHaveText(['2', '4']);
  await expect(location(page)).toContainText('次の命令 501');
  await step(page);
  await expect(values(page)).toHaveText(['4']);
  await expect(output(page)).toHaveText('');
  await step(page);
  await expect(values(page)).toHaveCount(0);
  await expect(output(page)).toHaveText('4');
});

test('variable 255 preserves 1200 digits on STORE and resets on restart', async ({ page }) => {
  const big = '-' + '9'.repeat(1200);
  await open(page, '101200 510200990255200 511200990255200');
  await page.getByLabel('標準入力').fill(big);
  await debug(page);
  await step(page);
  await expect(values(page)).toHaveText([big]);
  await tab(page, '変数');
  await expect(values(page)).toHaveCount(16);
  await expect(values(page).first()).toHaveText('0');
  await page.getByLabel('表示ページ').selectOption('240');
  const last = page.locator('.inspector [data-index="255"] dd');
  await expect(last).toHaveText('0');
  await last.scrollIntoViewIfNeeded();
  await expect(last).toBeInViewport();
  await step(page);
  await expect(last).toHaveText(big);
  await expect(last).toBeInViewport();
  await page.setViewportSize({ width: 360, height: 800 });
  await expect(last).toBeVisible();
  expect(await last.evaluate((el) => el.scrollWidth <= el.clientWidth)).toBe(true);
  await page.setViewportSize({ width: 1280, height: 800 });
  await expect(page.locator('.inspector .changed dd')).toHaveText([big]);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await tab(page, 'スタック');
  await expect(values(page)).toHaveText([big]);
  await debugButton(page, '先頭から再実行').click();
  await expect(page.locator('.inspector')).toContainText('スタックは空');
  await tab(page, '変数');
  await page.getByLabel('表示ページ').selectOption('240');
  await expect(last).toHaveText('0');
});

test('003.63 shows the live heap before and after allocation, store, realloc and free', async ({ page }) => {
  await sample(page, '003.63');
  await debug(page);
  await tab(page, 'ヒープ');
  await expect(page.locator('.inspector')).toContainText('確保中のブロックはありません');
  for (const op of ['510', '522', '521']) {
    await page.locator('.debug-op').filter({ hasText: op }).first().click();
  }
  await debugButton(page, '続行').click();
  await expect(values(page)).toHaveText(['0', '0']);
  await expect(page.locator('.blocks code')).toHaveText('4294967296');
  await debugButton(page, '続行').click();
  await expect(values(page)).toHaveText(['0', '42']);
  await step(page);
  await expect(values(page)).toHaveText(['0', '42', '0']);
  await expect(page.locator('.blocks code')).toHaveText('8589934592');
  await debugButton(page, '続行').click();
  await expect(location(page)).toContainText('次の命令 521');
  await step(page);
  await expect(page.locator('.inspector')).toContainText('確保中のブロックはありません');
  await expect(values(page)).toHaveCount(0);
  await expect(output(page)).toHaveText('42');
});

test('heap pages, signed integers and stack are readable after use-after-free fails', async ({ page }) => {
  const big = '-9007199254740993';
  await open(page, [
    '5002009901024200 520200 5102009900200',
    '5112009900200 50020099016200 600200 101200 523200',
    '5002009901200 520200 5102009901200',
    '5002009901200 520200 5102009902200',
    '5112009902200 521200 5112009902200 524200',
  ].join('\n'));
  await page.getByLabel('標準入力').fill(big);
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(page.getByRole('alert')).toContainText('5203524');
  await expect(values(page)).toHaveText(['12884901888']);
  await tab(page, 'ヒープ');
  await expect(page.locator('.blocks code')).toHaveText('8589934592');
  await debugButton(page, '次のブロック').click();
  await expect(page.locator('.blocks code')).toHaveText('4294967296');
  await expect(values(page)).toHaveCount(16);
  await debugButton(page, '次のページ').click();
  await expect(page.locator('.inspector [data-index="16"] dd')).toHaveText(big);
  await expect(values(page)).toHaveCount(16);
  await debugButton(page, '前のブロック').click();
  await expect(values(page)).toHaveText(['0']);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  await edit(page, '000200');
  await expect(page.locator('.inspector')).toHaveCount(0);
});

test('pause refreshes a deep stack, with only the selected page shown', async ({ page }) => {
  const pushes = Array.from({ length: 18 }, (_, i) => `500200990${i + 1}200 `).join('');
  await open(page, pushes + `700200990${pushes.length}200`);
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('実行中');
  await debugButton(page, '一時停止').click();
  await expect(status(page)).toContainText('一時停止中');
  await expect(page.locator('.debug-location')).toContainText('スタック 18 件・先頭 18');
  await expect(values(page)).toHaveCount(16);
  await expect(values(page).first()).toHaveText('18');
  await debugButton(page, '次のページ').click();
  await expect(values(page)).toHaveText(['2', '1']);
  await debugButton(page, '停止').click();
  await expect(page.locator('.inspector')).toHaveCount(0);
});

test('input is read-only while debugging and editable again after HALT', async ({ page }) => {
  await open(page, '101200 020200');
  await page.getByLabel('標準入力').fill('17');
  await debug(page);
  await tab(page, '入力');
  const stdin = page.getByLabel('標準入力');
  await expect(stdin).not.toBeEditable();
  await debugButton(page, '続行').click();
  await expect(output(page)).toHaveText('17');
  await expect(stdin).toBeEditable();
  await stdin.fill('29');
  await debugButton(page, '先頭から再実行').click();
  await debugButton(page, '続行').click();
  await expect(output(page)).toHaveText('29');
});

test('keep the inspected heap address and page when other blocks come and go', async ({ page }) => {
  await open(page, [
    '50020099032200 520200 5102009900200', // A, 32 cells
    '5002009901200 520200 5102009901200',  // B
    '5002009901200 520200 521200',         // allocate and free C
    '5112009900200 50020099016200 600200 50020099042200 523200', // A[16] = 42
    '5112009900200 521200', // free A, leaving only B
  ].join('\n'));
  await debug(page);
  await page.locator('.debug-op').filter({ hasText: '520' }).nth(2).click();
  await page.locator('.debug-op').filter({ hasText: '523' }).click();
  await debugButton(page, '続行').click();
  await expect(location(page)).toContainText('次の命令 520');
  await tab(page, 'ヒープ');
  await debugButton(page, '次のブロック').click();
  await debugButton(page, '次のページ').click();
  const address = page.locator('.blocks code');
  const cell = page.locator('.inspector [data-index="16"] dd');
  await expect(cell).toHaveText('0');
  for (const op of ['520', '521']) {
    await expect(location(page)).toContainText('次の命令 ' + op);
    await step(page);
    await expect(address).toHaveText('4294967296');
    await expect(cell).toHaveText('0');
    await expect(debugButton(page, '次のブロック')).toBeDisabled();
  }
  await debugButton(page, '続行').click();
  await expect(location(page)).toContainText('次の命令 523');
  await step(page);
  await expect(cell).toHaveText('42');
  await expect(page.locator('.inspector .changed dd')).toHaveText(['42']);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await expect(address).toHaveText('8589934592');
  await expect(values(page)).toHaveText(['0']);
  await expect(page.getByLabel('表示ページ')).toHaveCount(0);
});

test('a new tab loads versioned Wasm and keeps it across deployments', async ({ page }) => {
  const requests: string[] = [];
  await page.route('**/*.wasm', (route) => {
    requests.push(new URL(route.request().url()).pathname);
    return requests.length === 1 ? route.continue() : route.abort();
  });
  await page.reload();
  await expect(output(page)).toHaveText('Hello, World!');
  expect(requests).toHaveLength(1);
  expect(requests[0]).toMatch(/\/charless[.-][\w-]+\.wasm$/);
  await debug(page);
  await expect(location(page)).toContainText('次の命令 010');
  await debugButton(page, '先頭から再実行').click();
  await expect(status(page)).toContainText('一時停止中');
  expect(requests).toHaveLength(1);
});

test('the fixed Wasm URL still supports the previous debugger API', async ({ page }) => {
  const top = await page.evaluate(async () => {
    const response = await fetch('./charless.wasm');
    const { instance } = await WebAssembly.instantiate(await response.arrayBuffer());
    const vm = instance.exports as VmExports;
    vm._initialize();
    const source = new TextEncoder().encode('5002009907200');
    const ptr = vm.allocate(source.length + 1);
    const bytes = new Uint8Array(vm.memory.buffer, ptr, source.length + 1);
    bytes.set(source);
    bytes[source.length] = 0;
    vm.start(ptr, source.length);
    vm.release(ptr);
    vm.advance(1);
    const size = vm.stack_top(0, 0);
    const dest = vm.allocate(size);
    vm.stack_top(dest, size);
    const result = new TextDecoder().decode(new Uint8Array(vm.memory.buffer, dest, size - 1));
    vm.release(dest);
    return result;
  });
  expect(top).toBe('7');
});

test('retry after a 200 HTML response fetches Wasm again and retains only the working binary', async ({ page }) => {
  let requests = 0;
  await page.route('**/*.wasm', (route) => ++requests === 1
    ? route.fulfill({ status: 200, contentType: 'text/html', body: '<html>offline</html>' })
    : route.continue());
  await page.reload();
  await expect(status(page)).toHaveAttribute('data-status', 'unavailable');
  await run(page);
  await expect(output(page)).toHaveText('Hello, World!');
  await debug(page);
  await expect(status(page)).toHaveAttribute('data-status', 'paused');
  expect(requests).toBe(2);
});

test('retry bypasses a cached Wasm 404 and keeps the successful download', async ({ page }) => {
  // Playwright routing disables the browser cache. Model a cached response
  // at the fetch boundary so the retry must explicitly bypass it.
  await page.addInitScript(() => {
    const fetch = window.fetch.bind(window);
    window.wasmCacheModes = [];
    window.fetch = async (input, init) => {
      const request = new Request(input, init);
      if (new URL(request.url).pathname.endsWith('.wasm')) {
        window.wasmCacheModes.push(request.cache);
        if (request.cache !== 'reload') return new Response(null, { status: 404 });
      }
      return fetch(input, init);
    };
  });
  await page.reload();
  await expect(status(page)).toHaveAttribute('data-status', 'unavailable');
  await run(page);
  await expect(output(page)).toHaveText('Hello, World!');
  await debug(page);
  await expect(status(page)).toHaveAttribute('data-status', 'paused');
  expect(await page.evaluate(() => window.wasmCacheModes)).toEqual(['default', 'reload']);
});

test('stop cancels an unfinished Wasm download before restarting', async ({ page }) => {
  // Hold only the first request open until the browser aborts it.
  await page.route('**/*.wasm', () => {}, { times: 1 });
  const first = page.waitForRequest('**/*.wasm');
  await page.reload();
  const request = await first;
  await debugButton(page, '停止').click();
  await run(page);
  await expect.poll(() => request.failure()).not.toBeNull();
  await expect(output(page)).toHaveText('Hello, World!');
  await expect(status(page)).toHaveAttribute('data-status', 'done');
});

test('reject a loadable Wasm missing a debugger export before the first run', async ({ page }) => {
  // Hide just one export without changing the section length. The module
  // still initializes and can run Hello World, as the previous VM could.
  const binary = await readFile(new URL('../static/charless.wasm', import.meta.url));
  const offset = binary.indexOf('stack_value');
  expect(offset).toBeGreaterThan(0);
  binary.write('stack_other', offset);
  const { instance } = await WebAssembly.instantiate(binary);
  expect(instance.exports._initialize).toBeInstanceOf(Function);
  expect(instance.exports.stack_value).toBeUndefined();
  let requests = 0;
  await page.route('**/*.wasm', (route) => ++requests === 1
    ? route.fulfill({ status: 200, contentType: 'application/wasm', body: binary })
    : route.continue());
  await page.reload();
  await expect(status(page)).toHaveAttribute('data-status', 'unavailable');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 010');
  await debugButton(page, '1ステップ').click();
  await expect(output(page)).toContainText('Hello');
  expect(requests).toBe(2);
});

test('a VM runtime error does not discard a compatible Wasm', async ({ page }) => {
  // The initial sample has already loaded a working VM.
  let requests = 0;
  await page.route('**/*.wasm', (route) => {
    requests++;
    return route.abort();
  });
  await open(page, '501200');
  await run(page);
  await expect(page.getByRole('alert')).toContainText('5002');
  await debug(page);
  await expect(location(page)).toContainText('次の命令 501');
  expect(requests).toBe(0);
});

test('variable tab restores the changed row, page and scroll until the next stop', async ({ page }) => {
  await open(page, '5002009907200 510200990255200 5002009908200 510200990255200');
  await debug(page);
  await step(page);
  await tab(page, '変数');
  await page.getByLabel('表示ページ').selectOption('240');
  const last = page.locator('.inspector [data-index="255"] dd');
  await last.scrollIntoViewIfNeeded();
  await step(page);
  for (const other of ['スタック', '入力']) {
    await tab(page, other);
    await tab(page, '変数');
    await expect(last).toBeInViewport();
    await expect(page.locator('.inspector .changed dd')).toHaveText(['7']);
  }
  await debugButton(page, '前のページ').click();
  await expect(page.locator('.inspector [data-index="224"]')).toBeVisible();
  await expect(page.locator('.inspector .changed')).toHaveCount(0);
  await debugButton(page, '次のページ').click();
  await expect(page.locator('.inspector .changed dd')).toHaveText(['7']);
  await last.scrollIntoViewIfNeeded();
  await tab(page, 'スタック');
  await step(page);
  await tab(page, '変数');
  await expect(last).toHaveText('7');
  await expect(page.locator('.inspector .changed')).toHaveCount(0);
  await tab(page, 'スタック');
  await step(page);
  await tab(page, '変数');
  await expect(last).toHaveText('8');
  await expect(last).toBeInViewport();
  await debugButton(page, '先頭から再実行').click();
  await tab(page, '変数');
  await expect(page.locator('.inspector [data-index="0"] dd')).toHaveText('0');
});

test('heap tab restores its selection and rechecks addresses after hidden steps', async ({ page }) => {
  await open(page, [
    '50020099032200 520200 5102009900200', // A
    '50020099032200 520200 5102009901200', // B has the same indices as A
    '5112009900200 50020099016200 600200 50020099042200 523200',
    '5002009901200 520200', // C moves A to a different list index
    '5112009900200 521200', // free A while inspecting the stack
  ].join('\n'));
  await debug(page);
  await page.locator('.debug-op').filter({ hasText: '523' }).click();
  await debugButton(page, '続行').click();
  await expect(location(page)).toContainText('次の命令 523');
  await tab(page, 'ヒープ');
  await debugButton(page, '次のブロック').click();
  await debugButton(page, '次のページ').click();
  const address = page.locator('.blocks code');
  const cell = page.locator('.inspector [data-index="16"] dd');
  await expect(cell).toHaveText('0');
  await step(page);
  await tab(page, 'スタック');
  await tab(page, 'ヒープ');
  await expect(address).toHaveText('4294967296');
  await expect(page.locator('.inspector .changed dd')).toHaveText(['42']);
  await debugButton(page, '前のブロック').click();
  await expect(address).toHaveText('8589934592');
  await debugButton(page, '次のページ').click();
  await expect(cell).toHaveText('0');
  await expect(page.locator('.inspector .changed')).toHaveCount(0);
  await debugButton(page, '次のブロック').click();
  await expect(address).toHaveText('4294967296');
  await expect(page.locator('.inspector .changed')).toHaveCount(0);
  await debugButton(page, '次のページ').click();
  await expect(page.locator('.inspector .changed dd')).toHaveText(['42']);
  await tab(page, 'スタック');
  await step(page);
  await step(page);
  await tab(page, 'ヒープ');
  await expect(address).toHaveText('4294967296');
  await expect(cell).toHaveText('42');
  await expect(page.locator('.inspector .changed')).toHaveCount(0);
  await tab(page, 'スタック');
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await tab(page, 'ヒープ');
  await expect(address).toHaveText('12884901888');
  await expect(values(page)).toHaveText(['0']);
});

test('jump directly into a million-cell heap without rendering the intervening pages', async ({ page }) => {
  await open(page, '5002009901000000200 520200');
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await tab(page, 'ヒープ');
  const jump = page.getByRole('spinbutton', { name: '移動先ページ' });
  await expect(jump).toHaveAttribute('max', '62500');
  await jump.fill('31251');
  await jump.press('Enter');
  const rows = page.locator('.inspector .row');
  await expect(rows).toHaveCount(16);
  await expect(rows.first()).toHaveAttribute('data-index', '500000');
  await expect(rows.last()).toHaveAttribute('data-index', '500015');
  for (const invalid of ['0', '62501', '1.5', '']) {
    await jump.fill(invalid);
    await jump.press('Enter');
    await expect(jump).toHaveValue('31251');
    await expect(rows.first()).toHaveAttribute('data-index', '500000');
  }
  await jump.fill('62500');
  await jump.press('Tab');
  await expect(rows.last()).toHaveAttribute('data-index', '999999');
  await expect(debugButton(page, '次のページ')).toBeDisabled();
  await debugButton(page, '前のページ').click();
  await expect(jump).toHaveValue('62499');
});

test('commit a pending heap page before the continue shortcut', async ({ page }) => {
  const prefix = '5002009901000000200 520200 ';
  await open(page, prefix + `700200990${prefix.length}200`);
  await debug(page);
  await step(page);
  await step(page);
  await tab(page, 'ヒープ');
  const field = page.getByRole('spinbutton', { name: '移動先ページ' });
  const first = page.locator('.inspector .row').first();
  for (const shortcut of ['Control+Enter', 'Meta+Enter']) {
    await field.fill('31251');
    await field.press('Enter');
    await expect(first).toHaveAttribute('data-index', '500000');
    await field.fill('12');
    await field.press(shortcut);
    await expect(status(page)).toHaveAttribute('data-status', 'running');
    await debugButton(page, '一時停止').click();
    await expect(status(page)).toHaveAttribute('data-status', 'paused');
    await expect(field).toHaveValue('12');
    await expect(first).toHaveAttribute('data-index', '176');
    await debugButton(page, '次のページ').click();
    await expect(field).toHaveValue('13');
    await expect(first).toHaveAttribute('data-index', '192');
  }
  await debugButton(page, '停止').click();
});

test('input tab restores long stdin scroll without leaking into later runs', async ({ page }) => {
  const lines = Array.from({ length: 100 }, (_, i) => i + 1).join('\n');
  await open(page, '101200 020200');
  const stdin = page.getByLabel('標準入力');
  await stdin.fill(lines);
  await debug(page);
  await tab(page, '入力');
  const scroll = () => stdin.evaluate((node) => node.scrollTop);
  await stdin.evaluate((node) => { node.scrollTop = node.scrollHeight; });
  const bottom = await scroll();
  expect(bottom).toBeGreaterThan(0);
  await tab(page, '変数');
  await tab(page, '入力');
  await expect.poll(scroll).toBe(bottom);
  await expect(stdin).toHaveValue(lines);
  await debugButton(page, '先頭から再実行').click();
  await tab(page, '入力');
  await expect.poll(scroll).toBe(0);
});

test('page arrows follow the submitted jump even before the worker replies', async ({ page }) => {
  await open(page, '5002009901000000200 520200');
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await tab(page, 'ヒープ');
  const field = page.getByLabel('移動先ページ');
  const first = page.locator('.inspector .row').first();
  for (const [button, expected] of [['次のページ', 7201], ['前のページ', 7199]] as const) {
    for (const waitForReply of [false, true]) {
      await field.fill('132');
      await field.press('Enter');
      await expect(first).toHaveAttribute('data-index', '2096');
      await field.fill('7200');
      const arrow = debugButton(page, button);
      if (waitForReply) {
        await field.blur();
        await expect(first).toHaveAttribute('data-index', '115184');
        await arrow.click();
      } else {
        // Blur and click in one task so a worker reply cannot run between them.
        await arrow.evaluate((node) => {
          if (document.activeElement instanceof HTMLInputElement) document.activeElement.blur();
          if (node instanceof HTMLButtonElement) node.click();
        });
      }
      await expect(field).toHaveValue(String(expected));
      await expect(first).toHaveAttribute('data-index', String((expected - 1) * 16));
    }
  }
});

test('a jump away from either end enables arrows and queued clicks stop at the boundary', async ({ page }) => {
  await open(page, '5002009901000000200 520200');
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(status(page)).toContainText('正常終了');
  await tab(page, 'ヒープ');
  const field = page.getByLabel('移動先ページ');
  const first = page.locator('.inspector .row').first();
  for (const [end, draft, button, index] of [
    [1, 3, '前のページ', 0],
    [62500, 62498, '次のページ', 999984],
  ] as const) {
    await field.fill(String(end));
    await field.press('Enter');
    const arrow = debugButton(page, button);
    await expect(arrow).toBeDisabled();
    await field.fill(String(draft));
    await expect(arrow).toBeEnabled();
    await arrow.evaluate((node) => {
      if (document.activeElement instanceof HTMLInputElement) document.activeElement.blur();
      if (!(node instanceof HTMLButtonElement)) throw new Error('Expected a page button');
      node.click();
      node.click();
      node.click();
    });
    await expect(field).toHaveValue(String(end));
    await expect(first).toHaveAttribute('data-index', String(index));
    await expect(arrow).toBeDisabled();
  }
});

// Queue related UI events in one task. A worker reply cannot be rendered in
// between, and a subsequent step fences earlier requests when checking a return
// to the original page or tab.
async function inspectHeap(page: Page, program: string) {
  await open(page, program + ' 210200');
  await debug(page);
  await page.locator('.debug-op').filter({ hasText: '210' }).click();
  await debugButton(page, '続行').click();
  await expect(status(page)).toHaveAttribute('data-status', 'breakpoint');
  await tab(page, 'ヒープ');
}

test('queued block then page selection uses the new block', async ({ page }) => {
  await inspectHeap(page, '50020099032200 520200 '.repeat(3));
  await debugButton(page, '次のブロック').evaluate((button) => {
    if (!(button instanceof HTMLButtonElement)) throw new Error('Missing block button');
    button.click();
    const select = document.querySelector<HTMLSelectElement>('.inspector select')!;
    select.value = '16';
    select.dispatchEvent(new Event('change', { bubbles: true }));
  });
  await expect(page.locator('.inspector .row').first()).toHaveAttribute('data-index', '16');
  await expect(page.locator('.blocks code')).toHaveText('8589934592');
});

test('queued block arrows advance in order and stop at both ends', async ({ page }) => {
  await inspectHeap(page, '50020099032200 520200 '.repeat(3));
  for (const [label, base] of [['次のブロック', '4294967296'], ['前のブロック', '12884901888']]) {
    const arrow = debugButton(page, label);
    await arrow.evaluate((button) => {
      if (!(button instanceof HTMLButtonElement)) throw new Error('Missing block button');
      for (let i = 0; i < 3; i++) button.click();
    });
    await expect(page.locator('.blocks code')).toHaveText(base);
    await expect(arrow).toBeDisabled();
  }
});

async function queuePageNumbers(page: Page, first: string, second: string, commitBoth: boolean) {
  const field = page.getByLabel('移動先ページ');
  await field.fill(first);
  await field.evaluate((input, { second, commitBoth }) => {
    if (!(input instanceof HTMLInputElement)) throw new Error('Missing page input');
    const enter = () => input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    enter();
    input.value = second;
    input.dispatchEvent(new Event('input', { bubbles: true }));
    if (commitBoth) enter();
  }, { second, commitBoth });
}

test('queued jump reply preserves a newer unsubmitted page number', async ({ page }) => {
  await inspectHeap(page, '5002009901000000200 520200');
  const first = page.locator('.inspector .row').first();
  await queuePageNumbers(page, '710', '768', false);
  await expect(first).toHaveAttribute('data-index', '11344');
  const field = page.getByLabel('移動先ページ');
  await expect(field).toHaveValue('768');
  await field.press('Enter');
  await expect(first).toHaveAttribute('data-index', '12272');
});

test('queued jump back to the displayed page wins over the first jump', async ({ page }) => {
  await inspectHeap(page, '5002009901000000200 520200');
  const field = page.getByLabel('移動先ページ');
  const first = page.locator('.inspector .row').first();
  await field.fill('132');
  await field.press('Enter');
  await expect(first).toHaveAttribute('data-index', '2096');
  await queuePageNumbers(page, '7200', '132', true);
  await step(page);
  await expect(first).toHaveAttribute('data-index', '2096');
  await expect(field).toHaveValue('132');
});

test('queued tab round trip keeps the last tab and its page after a step', async ({ page }) => {
  await inspectHeap(page, '50020099032200 520200');
  await debugButton(page, '次のページ').click();
  const first = page.locator('.inspector .row').first();
  await expect(first).toHaveAttribute('data-index', '16');
  await page.locator('.views').evaluate((tabs) => {
    const buttons = [...tabs.querySelectorAll('button')];
    for (const name of ['スタック', 'ヒープ']) {
      buttons.find((button) => button.textContent?.trim() === name)!.click();
    }
  });
  await step(page);
  await expect(debugButton(page, 'ヒープ')).toHaveAttribute('aria-pressed', 'true');
  await expect(first).toHaveAttribute('data-index', '16');
  await expect(page.locator('.blocks code')).toHaveText('4294967296');
});

test('queued select and arrow back restore the page control as well as the rows', async ({ page }) => {
  await inspectHeap(page, '50020099048200 520200');
  const select = page.getByLabel('表示ページ');
  const first = page.locator('.inspector .row').first();
  await select.selectOption('16');
  await expect(first).toHaveAttribute('data-index', '16');
  await debugButton(page, '前のページ').evaluate((button) => {
    if (!(button instanceof HTMLButtonElement)) throw new Error('Missing page button');
    const select = document.querySelector<HTMLSelectElement>('.inspector select')!;
    select.value = '32';
    select.dispatchEvent(new Event('change', { bubbles: true }));
    button.click();
  });
  await step(page);
  await expect(first).toHaveAttribute('data-index', '16');
  await expect(select).toHaveValue('16');
});

for (const [initial, target, expectedPage] of [[1024, 4096, 100], [4096, 1024, 1]]) {
  test(`queued page jump checks the destination block (${initial} to ${target} cells)`, async ({ page }) => {
    await inspectHeap(page, `500200990${target}200 520200 500200990${initial}200 520200`);
    const field = page.getByLabel('移動先ページ');
    await expect(field).toHaveAttribute('max', String(initial / 16));
    await debugButton(page, '次のブロック').evaluate((button) => {
      if (!(button instanceof HTMLButtonElement)) throw new Error('Missing block button');
      button.click();
      const input = document.querySelector<HTMLInputElement>('.pages input')!;
      input.value = '100';
      input.dispatchEvent(new Event('input', { bubbles: true }));
      input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }));
    });
    await expect(page.locator('.blocks code')).toHaveText('4294967296');
    await expect(field).toHaveAttribute('max', String(target / 16));
    await expect(field).toHaveValue(String(expectedPage));
    await expect(page.locator('.inspector .row').first()).toHaveAttribute(
      'data-index', String((expectedPage - 1) * 16),
    );
  });
}

test('a retiring heap field cannot change the saved variables page on blur', async ({ page }) => {
  await inspectHeap(page, '5002009901024200 520200');
  await tab(page, '変数');
  const first = page.locator('.inspector .row').first();
  await page.getByLabel('表示ページ').selectOption('16');
  await expect(first).toHaveAttribute('data-index', '16');
  await tab(page, 'ヒープ');
  await debugButton(page, '変数').evaluate((button) => {
    if (!(button instanceof HTMLButtonElement)) throw new Error('Missing variables tab');
    button.click();
    const input = document.querySelector<HTMLInputElement>('.pages input')!;
    input.focus();
    input.value = '15';
    input.dispatchEvent(new Event('input', { bubbles: true }));
  });
  await expect(debugButton(page, '変数')).toHaveAttribute('aria-pressed', 'true');
  // Let removal of the old field fire blur before checking the final page.
  await step(page);
  await expect(first).toHaveAttribute('data-index', '16');
  await expect(page.getByLabel('表示ページ')).toHaveValue('16');
  await tab(page, 'ヒープ');
  await expect(page.getByLabel('移動先ページ')).toHaveValue('1');
});

test('a queued change from the old page list cannot move the next tab', async ({ page }) => {
  await inspectHeap(page, '50020099064200 520200');
  const first = page.locator('.inspector .row').first();
  await page.getByLabel('表示ページ').selectOption('16');
  await expect(first).toHaveAttribute('data-index', '16');
  await tab(page, '変数');
  await debugButton(page, 'ヒープ').evaluate((button) => {
    if (!(button instanceof HTMLButtonElement)) throw new Error('Missing heap tab');
    button.click();
    const select = document.querySelector<HTMLSelectElement>('.pages select')!;
    select.value = '48';
    select.dispatchEvent(new Event('change', { bubbles: true }));
  });
  await expect(debugButton(page, 'ヒープ')).toHaveAttribute('aria-pressed', 'true');
  await expect(first).toHaveAttribute('data-index', '16');
  await expect(page.getByLabel('表示ページ')).toHaveValue('16');
});

for (const width of [320, 330]) {
  test(`the full toolbar fits at ${width}px while a normal infinite run is active`, async ({ page }) => {
    await page.setViewportSize({ width, height: 650 });
    await open(page, '7002009900200');
    await run(page);
    await expect(status(page)).toHaveAttribute('data-status', 'running');
    const buttons = page.locator('.toolbar > details > summary, .toolbar .files > button, .toolbar .actions > button');
    for (const button of await buttons.all()) {
      await expect(button).toBeVisible();
      const rect = await button.boundingBox();
      expect(rect!.x).toBeGreaterThanOrEqual(0);
      expect(rect!.x + rect!.width).toBeLessThanOrEqual(width);
    }
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(width);
    await debugButton(page, '停止').click();
    await expect(status(page)).toHaveAttribute('data-status', 'stopped');
    await debug(page);
    await expect(status(page)).toHaveAttribute('data-status', 'paused');
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBeLessThanOrEqual(width);
  });
}

for (const outcome of ['done', 'error'] as const) {
  for (const control of ['停止', 'Escape'] as const) {
    test(`the retained ${outcome} debug inspector can be closed with ${control}`, async ({ page }) => {
      const source = outcome === 'done' ? '5002009901200020200000200' : '50020099072005002009900200603200';
      await open(page, source);
      await debug(page);
      await debugButton(page, '続行').click();
      await expect(status(page)).toHaveAttribute('data-status', outcome);
      await expect(page.locator('.inspector')).toBeVisible();
      if (outcome === 'done') await expect(output(page)).toHaveText('1');
      else await expect(page.getByRole('alert')).toContainText('660360327');
      if (control === 'Escape') await page.keyboard.press('Escape');
      else {
        await expect(debugButton(page, '停止')).toBeEnabled();
        await debugButton(page, '停止').click();
      }
      await expect(page.locator('.inspector')).toHaveCount(0);
      await expect(location(page)).toHaveCount(0);
      await expect(page.locator('.execution-range')).toHaveCount(0);
      await expect(page.getByLabel('標準入力')).toBeEditable();
      await expect(status(page)).toHaveAttribute('data-status', outcome);
      if (outcome === 'done') await expect(output(page)).toHaveText('1');
      else await expect(page.getByRole('alert')).toContainText('660360327');
      await expect(debugButton(page, '停止')).toBeDisabled();
      await debugButton(page, '先頭から再実行').click();
      await expect(status(page)).toHaveAttribute('data-status', 'paused');
      await expect(page.locator('.inspector')).toBeVisible();
    });
  }
}

test('Escape closes a retained debugger inspector even when the editor was enlarged', async ({ page }) => {
  await open(page, '000200');
  await debug(page);
  await debugButton(page, '続行').click();
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('.inspector')).toBeVisible();
  await page.getByTitle('拡大', { exact: true }).click();
  await expect(page.locator('.shell')).toHaveClass(/expanded/);
  await page.keyboard.press('Escape');
  await expect(page.locator('.shell')).not.toHaveClass(/expanded/);
  await expect(page.locator('.inspector')).toHaveCount(0);
  await expect(page.getByLabel('標準入力')).toBeVisible();
  await expect(status(page)).toHaveAttribute('data-status', 'done');
});
