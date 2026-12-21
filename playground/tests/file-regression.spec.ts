import { expect, test, type Page } from '@playwright/test';
import { readFile } from 'node:fs/promises';

const limit = 1024 * 1024;
const upload = (page: Page) => page.locator('input[type=file]');
const title = (page: Page) => page.locator('.editor h2');
const save = (page: Page) => page.getByTitle('保存', { exact: true });
const openButton = (page: Page) => page.getByTitle('開く', { exact: true });
const sampleMenu = (page: Page) => page.locator('summary');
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

async function downloadFallback(page: Page) {
  await page.addInitScript(() => Object.defineProperty(window, 'showSaveFilePicker', { value: undefined }));
}

async function visit(page: Page) {
  await page.goto('./');
  await expect(page.locator('.status')).toHaveAttribute('data-status', 'done');
}

for (const size of [limit - 1, limit]) {
  test(`Web saves and reopens a ${size}-byte UTF-8 source`, async ({ page }) => {
    await downloadFallback(page);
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
    await expect(dirty(page)).toHaveCount(1);
    await expect(page.locator('.toast')).toContainText('確認できません');
    page.once('dialog', (dialog) => dialog.accept());
    await pick(page, 'saved.63', await readFile(await download.path()));
    await expect(title(page)).toHaveText('saved.63');
    await expect(page.locator('.editor-foot')).toContainText(size + ' bytes');
  });
}

for (const [extra, text] of [[1, ' '], [3, 'あ']] as const) {
  test(`Web refuses an oversized source without clearing its edits (${text === ' ' ? 'ASCII' : 'UTF-8'})`, async ({ page }) => {
    await downloadFallback(page);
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

// Chromium's real download manager denies the export. Do not report a save
// or silently discard the edits merely because a download was requested.
test('denied browser downloads preserve unsaved edits and the discard guard', async ({ page, browser, browserName }) => {
  test.skip(browserName !== 'chromium', 'CDP download denial requires Chromium');
  await downloadFallback(page);
  const cdp = await browser.newBrowserCDPSession();
  try {
    const { browserContextIds } = await cdp.send('Target.getBrowserContexts');
    // Target info identifies the page's isolated Playwright browser context.
    const pageCdp = await page.context().newCDPSession(page);
    const { targetInfo } = await pageCdp.send('Target.getTargetInfo');
    expect(browserContextIds).toContain(targetInfo.browserContextId);
    await cdp.send('Browser.setDownloadBehavior', {
      behavior: 'deny', browserContextId: targetInfo.browserContextId, eventsEnabled: true,
    });
    await visit(page);
    await pick(page, 'source.63', '000200');
    await expect(title(page)).toHaveText('source.63');
    await append(page, ' ');
    const cancelled = new Promise<string>((resolve) => {
      cdp.on('Browser.downloadProgress', (event) => {
        if (event.state === 'canceled') resolve(event.state);
      });
    });
    await save(page).click();
    expect(await cancelled).toBe('canceled');
    await expect(dirty(page)).toHaveCount(1);
    await expect(page.locator('.toast')).not.toContainText('保存しました');
    await expect(page.locator('.toast')).not.toContainText('ダウンロードしました');

    const prompts: string[] = [];
    page.on('dialog', async (dialog) => {
      prompts.push(dialog.type());
      await dialog.dismiss();
    });
    await page.locator('summary').click();
    await page.getByRole('button', { name: '002.63' }).click();
    await expect(title(page)).toHaveText('source.63');
    expect(prompts).toEqual(['confirm']);

    // Use the cancelable event to check beforeunload's navigation guard,
    // without relying on automation-specific suppression of native prompts.
    expect(await page.evaluate(() => window.dispatchEvent(new Event('beforeunload', { cancelable: true })))).toBe(false);
    await expect(page.locator('.cm-content')).toHaveText('000200 ');
  } finally {
    await cdp.detach();
  }
});

declare global {
  interface Window {
    pickerCalls: string[];
    writeStarted: boolean;
    finishWrite: () => void;
  }
}

// The OS picker itself is not automatable in headless Chromium. Substitute
// only that boundary, then use real OPFS file handles/writables to verify bytes
// and when close makes them durable from the renderer.
async function installPicker(
  page: Page,
  mode: 'success' | 'cancel' | 'write-error' | 'close-error' | 'slow' | 'slow-cancel' | 'slow-close-error',
  destination = 'confirmed.63',
) {
  await page.addInitScript(({ mode, destination }) => {
    window.pickerCalls = [];
    const gate = new Promise<void>((resolve) => { window.finishWrite = resolve; });
    Object.defineProperty(window, 'showSaveFilePicker', {
      value: async (options: { suggestedName: string }) => {
        window.pickerCalls.push(options.suggestedName);
        if (mode === 'slow-cancel') {
          window.writeStarted = true;
          await gate;
        }
        if (mode === 'cancel' || mode === 'slow-cancel') throw new DOMException('cancelled', 'AbortError');
        const dir = await navigator.storage.getDirectory();
        const handle = await dir.getFileHandle(destination, { create: true });
        if (mode === 'success') return handle;
        return {
          name: handle.name,
          async createWritable() {
            const writable = await handle.createWritable();
            return {
              write: async (data: Blob) => {
                if (mode === 'write-error') throw new Error('書き込み失敗');
                await writable.write(data);
              },
              close: async () => {
                window.writeStarted = true;
                if (mode === 'slow' || mode === 'slow-close-error') await gate;
                if (mode === 'close-error' || mode === 'slow-close-error') throw new Error('確定失敗');
                await writable.close();
              },
              abort: () => writable.abort(),
            };
          },
        };
      },
    });
  }, { mode, destination });
}

async function confirmedBytes(page: Page, name = 'confirmed.63') {
  return page.evaluate(async (name) => {
    const dir = await navigator.storage.getDirectory();
    const handle = await dir.getFileHandle(name);
    return (await handle.getFile()).text();
  }, name);
}

async function openOpfsSource(page: Page, initialize = true) {
  // Headless picker substitution: open a real file snapshot from the same
  // OPFS handle the save picker will supply, not just a fixture of equal size.
  await upload(page).evaluate(async (node: HTMLInputElement, initialize) => {
    const dir = await navigator.storage.getDirectory();
    const handle = await dir.getFileHandle('source.63', { create: true });
    if (initialize) {
      const writable = await handle.createWritable();
      await writable.write('000200');
      await writable.close();
    }
    const transfer = new DataTransfer();
    transfer.items.add(await handle.getFile());
    node.files = transfer.files;
    node.dispatchEvent(new Event('change', { bubbles: true }));
  }, initialize);
  await expect(title(page)).toHaveText('source.63');
}

function canUnload(page: Page) {
  return page.evaluate(() => window.dispatchEvent(new Event('beforeunload', { cancelable: true })));
}

async function undoPendingSave(page: Page) {
  await append(page, ' ');
  await save(page).click();
  await expect.poll(() => page.evaluate(() => window.writeStarted)).toBe(true);
  await page.locator('.cm-content').focus();
  await page.keyboard.press('ControlOrMeta+z');
  await expect(page.locator('.cm-content')).toHaveText('000200');
  await expect(save(page)).toBeDisabled();
}

test('undo during a same-file Web save stays protected until the outgoing write settles', async ({ page }) => {
  await installPicker(page, 'slow', 'source.63');
  await visit(page);
  await openOpfsSource(page);
  await undoPendingSave(page);
  expect(await confirmedBytes(page, 'source.63')).toBe('000200');
  await expect(dirty(page)).toHaveCount(1);
  expect(await canUnload(page)).toBe(false);

  await expect(openButton(page)).toBeDisabled();
  await expect(sampleMenu(page)).toHaveAttribute('aria-disabled', 'true');
  await sampleMenu(page).evaluate((node) => (node as HTMLElement).click());
  await expect(page.locator('details')).not.toHaveAttribute('open', '');
  // A selection already queued in the browser must also be ignored.
  await pick(page, 'other.63', '010200265200');
  await expect(title(page)).toHaveText('source.63');

  await page.evaluate(() => window.finishWrite());
  await expect(save(page)).toBeEnabled();
  expect(await confirmedBytes(page, 'source.63')).toBe('000200 ');
  await expect(dirty(page)).toHaveCount(1);
  expect(await canUnload(page)).toBe(false);
  await page.locator('.cm-content').focus();
  await page.keyboard.press('ControlOrMeta+Shift+z');
  await expect(page.locator('.cm-content')).toHaveText('000200 ');
  await expect(dirty(page)).toHaveCount(0);
  expect(await canUnload(page)).toBe(true);
});

for (const mode of ['slow-cancel', 'slow-close-error'] as const) {
  test(`undo during Web ${mode} is protected until the save fails or cancels`, async ({ page }) => {
    await installPicker(page, mode, 'source.63');
    await visit(page);
    await openOpfsSource(page);
    await undoPendingSave(page);
    await expect(dirty(page)).toHaveCount(1);
    expect(await canUnload(page)).toBe(false);
    await expect(openButton(page)).toBeDisabled();
    await expect(sampleMenu(page)).toHaveAttribute('aria-disabled', 'true');
    await page.evaluate(() => window.finishWrite());
    await expect(save(page)).toBeEnabled();
    await expect(openButton(page)).toBeEnabled();
    await expect(sampleMenu(page)).toHaveAttribute('aria-disabled', 'false');
    expect(await confirmedBytes(page, 'source.63')).toBe('000200');
    await expect(dirty(page)).toHaveCount(0);
    expect(await canUnload(page)).toBe(true);
    await expect(page.locator('.toast')).toContainText(mode === 'slow-cancel' ? 'キャンセル' : '確定失敗');
  });
}

test('reopening the same file cannot adopt stale bytes during the outgoing Web write', async ({ page }) => {
  await installPicker(page, 'slow', 'source.63');
  await visit(page);
  await openOpfsSource(page);
  await undoPendingSave(page);
  const prompts: string[] = [];
  page.on('dialog', async (dialog) => {
    prompts.push(dialog.type());
    await dialog.accept();
  });
  // Dispatch a real snapshot of the same OPFS file directly to the upload
  // control, as if a browser picker had already been open before the save.
  await openOpfsSource(page, false);
  await expect(upload(page)).toHaveValue('');
  await page.evaluate(() => window.finishWrite());
  await expect(save(page)).toBeEnabled();
  expect(prompts).toEqual([]);
  expect(await confirmedBytes(page, 'source.63')).toBe('000200 ');
  await expect(page.locator('.cm-content')).toHaveText('000200');
  await expect(dirty(page)).toHaveCount(1);
  expect(await canUnload(page)).toBe(false);

  // After the write settles, the user can explicitly discard the undo and
  // reopen the committed file. The new editor and disk now agree.
  await expect(openButton(page)).toBeEnabled();
  await expect(sampleMenu(page)).toHaveAttribute('aria-disabled', 'false');
  await openOpfsSource(page, false);
  await expect(page.locator('.cm-content')).toHaveText('000200 ');
  expect(prompts).toEqual(['confirm']);
  await expect(dirty(page)).toHaveCount(0);
  expect(await canUnload(page)).toBe(true);
});

test('unchanged Web snapshot stays clean but replacement and unload wait for the pending write', async ({ page }) => {
  await installPicker(page, 'slow', 'source.63');
  await visit(page);
  await openOpfsSource(page);
  await save(page).click();
  await expect.poll(() => page.evaluate(() => window.writeStarted)).toBe(true);
  await expect(dirty(page)).toHaveCount(0);
  expect(await canUnload(page)).toBe(false);
  await expect(openButton(page)).toBeDisabled();
  await expect(sampleMenu(page)).toHaveAttribute('aria-disabled', 'true');
  await page.evaluate(() => window.finishWrite());
  await expect(save(page)).toBeEnabled();
  expect(await confirmedBytes(page, 'source.63')).toBe('000200');
  expect(await canUnload(page)).toBe(true);
  await expect(openButton(page)).toBeEnabled();
  await sampleMenu(page).click();
  await page.getByRole('button', { name: '002.63' }).click();
  await expect(title(page)).toHaveText('002.63');
});

test('Web picker save clears the dirty flag only after a confirmed write', async ({ page }) => {
  await installPicker(page, 'success');
  await visit(page);
  await pick(page, 'source.63', '900200 あ\r\n000200');
  await expect(title(page)).toHaveText('source.63');
  await append(page, ' ');
  await save(page).click();
  await expect(title(page)).toHaveText('confirmed.63');
  await expect(dirty(page)).toHaveCount(0);
  expect(await confirmedBytes(page)).toBe('900200 あ\r\n000200 ');
  expect(await page.evaluate(() => window.pickerCalls)).toEqual(['source.63']);
  await expect(page.locator('.toast')).toContainText('保存しました');
  expect(await page.evaluate(() => window.dispatchEvent(new Event('beforeunload', { cancelable: true })))).toBe(true);
});

for (const mode of ['cancel', 'write-error', 'close-error'] as const) {
  test(`Web picker ${mode} never marks the uncommitted edit saved`, async ({ page }) => {
    await installPicker(page, mode);
    await visit(page);
    await pick(page, 'source.63', '000200');
    await expect(title(page)).toHaveText('source.63');
    await append(page, ' ');
    await save(page).click();
    await expect.poll(() => page.evaluate(() => window.pickerCalls)).toEqual(['source.63']);
    await expect(save(page)).toBeEnabled();
    await expect(dirty(page)).toHaveCount(1);
    await expect(title(page)).toHaveText('source.63');
    if (mode !== 'cancel') {
      await expect(page.locator('.toast')).toContainText(mode === 'write-error' ? '書き込み失敗' : '確定失敗');
      expect(await confirmedBytes(page)).toBe('');
    }
    expect(await page.evaluate(() => window.dispatchEvent(new Event('beforeunload', { cancelable: true })))).toBe(false);
  });
}

test('Web save uses the requested snapshot and preserves editor selection and newer edits', async ({ page }) => {
  await installPicker(page, 'slow');
  await visit(page);
  await pick(page, 'source.63', '000200');
  await expect(title(page)).toHaveText('source.63');
  await append(page, ' ');
  const content = page.locator('.cm-content');
  await page.keyboard.press('Shift+ArrowLeft');
  await page.keyboard.press('ControlOrMeta+s');
  await expect.poll(() => page.evaluate(() => window.writeStarted)).toBe(true);
  await expect(dirty(page)).toHaveCount(1);
  await expect(save(page)).toBeDisabled();
  // An additional shortcut must not start another save, and the editor
  // remains focused with the pending save's selection intact.
  await page.keyboard.press('ControlOrMeta+s');
  await expect(content).toBeFocused();
  expect(await page.evaluate(() => window.getSelection()?.toString())).toBe(' ');
  await page.keyboard.insertText('あ');
  await page.evaluate(() => window.finishWrite());
  await expect(save(page)).toBeEnabled();
  expect(await confirmedBytes(page)).toBe('000200 ');
  await expect(dirty(page)).toHaveCount(1);
  await expect(content).toHaveText('000200あ');
  expect(await page.evaluate(() => window.pickerCalls)).toEqual(['source.63']);
});

test('a pending Web save locks file replacement and the next document loads only after settlement', async ({ page }) => {
  await installPicker(page, 'slow');
  await visit(page);
  await pick(page, 'source.63', '000200');
  await expect(title(page)).toHaveText('source.63');
  await append(page, ' ');
  await save(page).click();
  await expect.poll(() => page.evaluate(() => window.writeStarted)).toBe(true);
  await expect(dirty(page)).toHaveCount(1);
  await expect(openButton(page)).toBeDisabled();
  await pick(page, 'latest.63', '010200265200');
  await expect(upload(page)).toHaveValue('');
  await expect(title(page)).toHaveText('source.63');
  await page.evaluate(() => window.finishWrite());
  await expect(save(page)).toBeEnabled();
  expect(await confirmedBytes(page)).toBe('000200 ');
  await expect(title(page)).toHaveText('confirmed.63');
  await expect(dirty(page)).toHaveCount(0);
  await pick(page, 'latest.63', '010200265200');
  await expect(title(page)).toHaveText('latest.63');
  await append(page, ' ');
  await expect(dirty(page)).toHaveCount(1);
  await expect(page.locator('.cm-content')).toHaveText('010200265200 ');
});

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

for (const timing of ['pending', 'settled'] as const) {
  test(`a read started before a Web save is obsolete when it finishes after the save is ${timing}`, async ({ page }) => {
    await installPicker(page, 'slow');
    await startSlowRead(page);
    await save(page).click();
    await expect.poll(() => page.evaluate(() => window.writeStarted)).toBe(true);
    if (timing === 'pending') await finishSlowRead(page);
    await page.evaluate(() => window.finishWrite());
    await expect(save(page)).toBeEnabled();
    if (timing === 'settled') await finishSlowRead(page);
    await expect(title(page)).toHaveText('confirmed.63');
    await expect(dirty(page)).toHaveCount(0);
    expect(await confirmedBytes(page)).toBe(await readFile(new URL('../../tests/001.63', import.meta.url), 'utf8'));
  });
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

test('a long saved filename stays readable within a narrow Web viewport', async ({ page }) => {
  const destination = 'a'.repeat(200) + '.63';
  await page.setViewportSize({ width: 320, height: 650 });
  await installPicker(page, 'success', destination);
  await visit(page);
  await pick(page, 'source.63', '000200');
  await expect(title(page)).toHaveText('source.63');
  await append(page, ' ');
  await save(page).click();
  await expect(title(page)).toHaveText(destination);
  expect(await confirmedBytes(page, destination)).toBe('000200 ');
  const toast = page.locator('.toast');
  await expect(toast).toHaveText(destination + ' を保存しました');
  const rect = await toast.boundingBox();
  expect(rect!.x).toBeGreaterThanOrEqual(0);
  expect(rect!.x + rect!.width).toBeLessThanOrEqual(320);
  expect(await toast.evaluate((node) => node.scrollWidth)).toBeLessThanOrEqual(await toast.evaluate((node) => node.clientWidth));
  await expect(dirty(page)).toHaveCount(0);
});
