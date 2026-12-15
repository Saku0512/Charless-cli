import { test, expect } from '@playwright/test';
import { readFile } from 'node:fs/promises';

const run = (page) => page.getByRole('button', { name: '実行', exact: true }).click();
const output = (page) => page.locator('pre');
const status = (page) => page.locator('.status');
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

test('samples, 64-bit heap addresses and large integers run locally', async ({ page, baseURL }) => {
  const unexpected = [];
  page.on('request', (request) => {
    const localWorker = request.url().startsWith('blob:' + new URL(baseURL).origin + '/');
    if ((!localWorker && !request.url().startsWith(baseURL)) || request.method() !== 'GET')
      unexpected.push(request.url());
  });
  await expect(page.locator('.syntax-comment').first()).toContainText('900200');
  await expect(page.locator('.syntax-op').first()).toHaveText('010');
  await expect(page.locator('.syntax-separator').first()).toHaveText('200');
  await expect(page.locator('.syntax-value').first()).toHaveText('2723101310831083111244232');
  await sample(page, '加算');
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

test('mobile layout allows opening examples and rerunning', async ({ page }) => {
  await page.setViewportSize({ width: 360, height: 780 });
  await sample(page, '加算');
  await run(page);
  await expect(output(page)).toHaveText('42');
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
