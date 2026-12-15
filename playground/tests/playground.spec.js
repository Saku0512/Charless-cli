import { test, expect } from '@playwright/test';
import { readFile } from 'node:fs/promises';

const run = (page) => page.getByRole('button', { name: '実行', exact: true }).click();
const output = (page) => page.locator('pre');
const status = (page) => page.locator('.status');
const debug = (page) => page.getByRole('button', { name: 'デバッグ開始', exact: true }).click();
const debugButton = (page, name) => page.getByRole('button', { name, exact: true });
const location = (page) => page.locator('[data-current-instruction]');
async function sample(page, name) {
  await page.locator('summary').click();
  await page.getByRole('button', { name }).click();
}
async function edit(page, text) {
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+a');
  await page.keyboard.insertText(text);
}
async function open(page, source) {
  await page.locator('input[type=file]').setInputFiles({
    name: '例 1.63',
    mimeType: 'text/plain',
    buffer: Buffer.from(source),
  });
  await expect(page.locator('.editor h2')).toHaveText('例 1.63');
}

test.beforeEach(async ({ page }) => {
  await page.goto('./');
  await expect(output(page)).toHaveText('Hello, World!');
  await expect(status(page)).toContainText('正常終了');
});

async function sampleSource(name) {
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
  const unexpected = [];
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
  await page.locator('.error button').click();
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
