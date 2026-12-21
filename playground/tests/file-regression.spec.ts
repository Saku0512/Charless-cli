import { expect, test, type Page } from '@playwright/test';
import { readFile } from 'node:fs/promises';

const limit = 1024 * 1024;
const upload = (page: Page) => page.locator('input[type=file]');
const title = (page: Page) => page.locator('.editor h2');
const save = (page: Page) => page.getByTitle('保存', { exact: true });
const dirty = (page: Page) => page.getByLabel('未保存');
const file = (name: string, source: string | Buffer) => ({
  name, mimeType: 'text/plain', buffer: Buffer.from(source),
});

function sourceWithBytes(size: number) {
  const line = '900200 ' + 'x'.repeat(120) + '\n';
  return line.repeat(Math.floor(size / line.length)) + ' '.repeat(size % line.length);
}

async function pick(page: Page, name: string, source: string | Buffer) {
  await upload(page).setInputFiles(file(name, source));
}

async function append(page: Page, text: string) {
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+End');
  await page.keyboard.insertText(text);
}

async function visit(page: Page) {
  await page.goto('./');
  await expect(page.locator('.status')).toHaveAttribute('data-status', 'done');
}

for (const size of [limit - 1, limit]) {
  test(`Web saves and reopens a ${size}-byte UTF-8 source`, async ({ page }) => {
    await visit(page);
    // The final character is three bytes, not one.
    const prefix = sourceWithBytes(size - 3);
    await pick(page, 'boundary.63', prefix);
    await expect(title(page)).toHaveText('boundary.63');
    await append(page, 'あ');
    await expect(page.locator('.editor-foot')).toContainText(size + ' bytes');
    await expect(dirty(page)).toHaveCount(1);
    const downloaded = page.waitForEvent('download');
    await save(page).click();
    const download = await downloaded;
    expect(await readFile(await download.path(), 'utf8')).toBe(prefix + 'あ');
    await expect(dirty(page)).toHaveCount(0);
    await pick(page, 'saved.63', await readFile(await download.path()));
    await expect(title(page)).toHaveText('saved.63');
    await expect(page.locator('.editor-foot')).toContainText(size + ' bytes');
  });
}

for (const [extra, text] of [[1, ' '], [3, 'あ']] as const) {
  test(`Web refuses an oversized source without clearing its edits (${text === ' ' ? 'ASCII' : 'UTF-8'})`, async ({ page }) => {
    await visit(page);
    const prefix = sourceWithBytes(limit + 1 - extra);
    await pick(page, 'boundary.63', prefix);
    await expect(title(page)).toHaveText('boundary.63');
    await append(page, text);
    await expect(page.locator('.editor-foot')).toContainText((limit + 1) + ' bytes');
    const downloads: string[] = [];
    page.on('download', (download) => downloads.push(download.suggestedFilename()));
    await save(page).click();
    await expect(page.locator('.toast')).toContainText('1 MiB');
    await expect(dirty(page)).toHaveCount(1);
    expect(downloads).toEqual([]);
    // Reopening an oversized file is rejected with the old source still present.
    await pick(page, 'oversized.63', prefix + text);
    await expect(page.locator('.toast')).toContainText('1 MiB');
    await expect(title(page)).toHaveText('boundary.63');
    await expect(dirty(page)).toHaveCount(1);
    // Once edited back under the limit, the source can be saved and reopened.
    await page.locator('.cm-content').click();
    await page.keyboard.press('ControlOrMeta+End');
    await page.keyboard.press('Backspace');
    const downloaded = page.waitForEvent('download');
    await save(page).click();
    const download = await downloaded;
    await expect(dirty(page)).toHaveCount(0);
    expect(await readFile(await download.path(), 'utf8')).toBe(prefix);
    await pick(page, 'saved.63', await readFile(await download.path()));
    await expect(title(page)).toHaveText('saved.63');
  });
}

declare global {
  interface Window {
    slowReadStarted: boolean;
    slowReadFinished: boolean;
    finishSlowRead: () => void;
  }
}

async function startSlowRead(page: Page, invalid = false, edited = false) {
  await page.addInitScript(() => {
    const original = File.prototype.arrayBuffer;
    const gate = new Promise<void>((resolve) => { window.finishSlowRead = resolve; });
    File.prototype.arrayBuffer = async function () {
      if (this.name !== 'slow.63') return original.call(this);
      window.slowReadStarted = true;
      await gate;
      try {
        return await original.call(this);
      } finally {
        window.slowReadFinished = true;
      }
    };
  });
  await visit(page);
  if (edited) await append(page, ' ');
  await pick(page, 'slow.63', invalid ? Buffer.from([0xff]) : '010200265200');
  await expect.poll(() => page.evaluate(() => window.slowReadStarted)).toBe(true);
}

async function finishSlowRead(page: Page) {
  await page.evaluate(() => window.finishSlowRead());
  await expect.poll(() => page.evaluate(() => window.slowReadFinished)).toBe(true);
  // Wait for the application promise and its Svelte update, not an arbitrary read delay.
  await page.evaluate(() => new Promise<void>((resolve) => {
    requestAnimationFrame(() => requestAnimationFrame(() => resolve()));
  }));
}

test('a late file read cannot replace a newer file selection', async ({ page }) => {
  await startSlowRead(page);
  await pick(page, 'latest.63', '010200266200');
  await expect(title(page)).toHaveText('latest.63');
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('latest.63');
  await expect(page.locator('.cm-content')).toHaveText('010200266200');
});

test('a late file read cannot replace a newer sample selection', async ({ page }) => {
  await startSlowRead(page);
  await page.locator('summary').click();
  await page.getByRole('button', { name: '002.63' }).click();
  await expect(title(page)).toHaveText('002.63');
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('002.63');
});

test('a late file read cannot discard editing performed after the selection', async ({ page }) => {
  await startSlowRead(page);
  const prompts: string[] = [];
  page.on('dialog', async (dialog) => {
    prompts.push(dialog.message());
    await dialog.accept();
  });
  await append(page, ' ');
  await expect(dirty(page)).toHaveCount(1);
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('001.63');
  await expect(dirty(page)).toHaveCount(1);
  expect(prompts).toEqual([]);
});

test('a failed newer selection also supersedes a pending older selection', async ({ page }) => {
  await startSlowRead(page);
  await pick(page, 'invalid.63', Buffer.from([0xff]));
  await expect(page.locator('.toast')).toContainText('UTF-8');
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('001.63');
});

test('an obsolete error does not display after a successful newer selection', async ({ page }) => {
  await startSlowRead(page, true);
  await pick(page, 'latest.63', '010200266200');
  await expect(title(page)).toHaveText('latest.63');
  await finishSlowRead(page);
  expect(await page.locator('.toast').count()).toBe(0);
});

test('canceling a new picker also supersedes a pending older selection', async ({ page }) => {
  await startSlowRead(page);
  await upload(page).dispatchEvent('cancel');
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('001.63');
});

test('declining a discard prompt invalidates a pending older selection', async ({ page }) => {
  await startSlowRead(page, false, true);
  const prompts: string[] = [];
  page.on('dialog', async (dialog) => {
    prompts.push(dialog.message());
    await dialog.dismiss();
  });
  await page.locator('summary').click();
  await page.getByRole('button', { name: '002.63' }).click();
  await finishSlowRead(page);
  await expect(title(page)).toHaveText('001.63');
  await expect(dirty(page)).toHaveCount(1);
  expect(prompts).toHaveLength(1);
});

test('desktop retains dirty source and filename on conflict or canceled Save As', async ({ page }) => {
  await page.addInitScript(() => {
    window.isTauri = true;
    window.calls = [];
    let cancelSaveAs = true;
    window.__TAURI_INTERNALS__ = {
      async invoke(cmd, args) {
        window.calls.push([cmd, args]);
        if (cmd === 'open_document') return ['source.63', '000200'];
        if (cmd === 'save_document') {
          if (!args.saveAs) throw '保存先のファイルが外部で変更されました。名前を付けて保存してください。';
          if (cancelSaveAs) {
            cancelSaveAs = false;
            return null;
          }
          return 'copy.63';
        }
      },
    };
  });
  await visit(page);
  await page.getByTitle('開く', { exact: true }).click();
  await expect(title(page)).toHaveText('source.63');
  await append(page, ' ');
  await expect(dirty(page)).toHaveCount(1);
  const calls = () => page.evaluate(() => window.calls);
  const pending = ['save_document', { source: '000200 ', saveAs: false }];
  await save(page).click();
  await expect(page.locator('.toast')).toContainText('外部で変更');
  await expect(dirty(page)).toHaveCount(1);
  await expect(title(page)).toHaveText('source.63');
  await expect.poll(calls).toContainEqual(pending);

  const saveAs = page.getByTitle('名前を付けて保存', { exact: true });
  await saveAs.click();
  await expect.poll(calls).toContainEqual(['save_document', { source: '000200 ', saveAs: true }]);
  await expect(saveAs).toBeEnabled();
  await expect(dirty(page)).toHaveCount(1);
  await expect(title(page)).toHaveText('source.63');

  // A canceled picker must leave the subsequent normal save bound to
  // the existing file, and a second conflict must not clear the edit.
  await save(page).click();
  await expect.poll(async () => (await calls()).filter(
    (call) => JSON.stringify(call) === JSON.stringify(pending),
  ).length).toBe(2);
  await expect(dirty(page)).toHaveCount(1);
  await saveAs.click();
  await expect(title(page)).toHaveText('copy.63');
  await expect(dirty(page)).toHaveCount(0);
  await expect(page.locator('.cm-content')).toHaveText('000200 ');

  await page.getByTitle('新規作成', { exact: true }).click();
  await expect(title(page)).toHaveText('untitled.63');
  await expect.poll(calls).toContainEqual(['close_document', {}]);
});
