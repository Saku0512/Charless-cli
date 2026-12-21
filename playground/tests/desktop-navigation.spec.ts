import { test, expect, type Page } from '@playwright/test';

async function start(page: Page, desktop: boolean) {
  if (desktop) {
    await page.addInitScript(() => {
      Object.assign(window, {
        isTauri: true,
        __TAURI_INTERNALS__: { async invoke(cmd: string) {
          if (cmd === 'open_document') return ['local.63', '000200'];
        } },
      });
    });
  }
  await page.goto('./');
  await expect(page.locator('.status')).toContainText('正常終了');
  if (desktop) {
    await page.getByTitle('開く', { exact: true }).click();
    await expect(page.locator('.editor h2')).toHaveText('local.63');
  }
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+a');
  await page.keyboard.insertText('101200020200');
  await expect(page.locator('.cm-content')).toHaveText('101200020200');
  await expect(page.getByLabel('未保存')).toHaveCount(1);
}

// Observe whether the desktop's *window capture* guard prevented the native
// default. Downstream CodeMirror drag/paste handlers must not mask a failure.
async function blocked(page: Page, selector: string, kind: string, payload?: 'file' | 'url' | 'text') {
  return page.evaluate(({ selector, kind, payload }) => {
    const target = document.querySelector(selector)!;
    let captureDefaultPrevented = false;
    window.addEventListener(kind, (event) => {
      captureDefaultPrevented = event.defaultPrevented;
    }, { capture: true, once: true });
    const init = { bubbles: true, cancelable: true };
    if (payload) {
      const dataTransfer = new DataTransfer();
      if (payload === 'file') dataTransfer.items.add(new File(['000200'], 'other.63'));
      else dataTransfer.setData(payload === 'url' ? 'text/uri-list' : 'text/plain', 'https://example.test/');
      target.dispatchEvent(new DragEvent(kind, { ...init, dataTransfer }));
    } else target.dispatchEvent(new MouseEvent(kind, { ...init, button: 2 }));
    return captureDefaultPrevented;
  }, { selector, kind, payload });
}

test('desktop prevents native WebView navigation without replacing unsaved source', async ({ page }) => {
  await start(page, true);
  // In packaged Linux WebKit this event on the footer opens a native menu
  // with Reload, which used to discard the editor immediately. Menus may
  // expose different navigation actions on other WebView runtimes.
  for (const selector of ['footer', '.cm-content', '.console', 'header nav a']) {
    expect(await blocked(page, selector, 'contextmenu')).toBe(true);
  }
});

test('desktop rejects file and URL drops but keeps text dragging in editors', async ({ page }) => {
  await start(page, true);
  // The application has dragDropEnabled=false; a WebView may otherwise
  // navigate to dropped files or URLs. Do not suppress text drag in edits.
  for (const kind of ['dragover', 'drop']) {
    for (const payload of ['file', 'url'] as const) {
      for (const selector of ['footer', '.cm-content', 'textarea[aria-label="標準入力"]']) {
        expect(await blocked(page, selector, kind, payload)).toBe(true);
      }
    }
    expect(await blocked(page, 'footer', kind, 'text')).toBe(true);
    expect(await blocked(page, '.cm-content', kind, 'text')).toBe(false);
    expect(await blocked(page, 'textarea[aria-label="標準入力"]', kind, 'text')).toBe(false);
  }
  // Unrelated keyboard editing and normal new-window links stay available.
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+a');
  await page.keyboard.insertText('000200');
  await expect(page.getByLabel('未保存')).toHaveCount(0);
  await expect(page.locator('header nav a').first()).toHaveAttribute('target', '_blank');
});

test('desktop stays protected against any remaining unload route while dirty', async ({ page }) => {
  await start(page, true);
  const canUnload = () => page.evaluate(() => window.dispatchEvent(new Event('beforeunload', { cancelable: true })));
  expect(await canUnload()).toBe(false);
  await page.locator('.cm-content').click();
  await page.keyboard.press('ControlOrMeta+a');
  await page.keyboard.insertText('000200');
  await expect(page.getByLabel('未保存')).toHaveCount(0);
  expect(await canUnload()).toBe(true);
});

test('desktop-only WebView navigation guard does not disable ordinary browser menus', async ({ page }) => {
  await start(page, false);
  expect(await blocked(page, 'footer', 'contextmenu')).toBe(false);
  expect(await blocked(page, 'footer', 'dragover', 'file')).toBe(false);
  expect(await blocked(page, 'footer', 'drop', 'url')).toBe(false);
});
