import { test, expect, type Page } from '@playwright/test';
import { readFile } from 'node:fs/promises';

const run = (page: Page) => page.getByRole('button', { name: '実行', exact: true }).click();
const debug = (page: Page) =>
  page.getByRole('button', { name: 'デバッグ開始', exact: true }).click();
const status = (page: Page) => page.locator('.status');

async function open(page: Page, source: string) {
  await page.addInitScript(() => Object.defineProperty(window, 'showSaveFilePicker', { value: undefined }));
  await page.goto('./');
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await page.locator('input[type=file]').setInputFiles({
    name: 'mixed.63',
    mimeType: 'text/plain',
    buffer: Buffer.from(source),
  });
  await expect(page.locator('.editor h2')).toHaveText('mixed.63');
}

async function savedSource(page: Page) {
  const download = page.waitForEvent('download');
  await page.getByTitle('保存', { exact: true }).click();
  return readFile(await (await download).path(), 'utf8');
}

async function undo(page: Page) {
  await page.locator('.cm-content').focus();
  await page.keyboard.press('ControlOrMeta+z');
}

async function redo(page: Page) {
  await page.locator('.cm-content').focus();
  await page.keyboard.press('ControlOrMeta+Shift+z');
}

test('undo and redo restore the exact LF byte in a mixed CRLF/LF jump program', async ({ page }) => {
  const source = '70020099025200\r\n900200 x\n010200265200';
  const edited = source.replace('x\n', 'x');
  await open(page, source);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('pre')).toHaveText('A');
  await page.locator('.cm-line').nth(2).click();
  await page.keyboard.press('Home');
  await page.keyboard.press('Backspace');
  expect(await savedSource(page)).toBe(edited);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');

  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('pre')).toHaveText('A');
  await debug(page);
  await page.getByRole('button', { name: '1ステップ', exact: true }).click();
  await expect(page.locator('[data-current-instruction]')).toContainText('010 ・26〜37 バイト目');
  await expect(page.locator('.execution-range')).toHaveText('010200265200');

  await redo(page);
  expect(await savedSource(page)).toBe(edited);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'error');
  await undo(page);
  expect(await savedSource(page)).toBe(source);
});

test('multiline replacement and grouped edits preserve an original CR and LF with UTF-8 data', async ({
  page,
}) => {
  const source = '901200 例😀\r\nA\rB\nC 901200\r\n5002009901200020200';
  await open(page, source);
  await page.locator('.cm-line').nth(1).click();
  await page.keyboard.press('Home');
  await page.keyboard.press('Shift+ArrowDown');
  await page.keyboard.press('Shift+ArrowDown');
  await page.keyboard.insertText('X\nY\n');
  const edited = source.replace('A\rB\n', 'X\r\nY\r\n');
  expect(await savedSource(page)).toBe(edited);

  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await redo(page);
  expect(await savedSource(page)).toBe(edited);
  await undo(page);
  await page.locator('.cm-line').nth(1).click();
  await page.keyboard.press('End');
  // Consecutive Delete events remove CR then the following character and LF.
  await page.keyboard.press('Delete');
  await page.keyboard.press('Delete');
  await page.keyboard.press('Delete');
  expect(await savedSource(page)).toBe(source.replace('A\rB\nC', 'AC'));
  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await redo(page);
  expect(await savedSource(page)).toBe(source.replace('A\rB\nC', 'AC'));
  await undo(page);
  await debug(page);
  const prefix = source.slice(0, source.indexOf('500'));
  await expect(page.locator('[data-current-instruction]')).toContainText(
    `500 ・${Buffer.byteLength(prefix) + 1}〜${Buffer.byteLength(prefix) + 13} バイト目`,
  );
  await expect(page.locator('.execution-range')).toHaveText('5002009901200');
});

test('a CR immediately followed by LF after deletion is displayed as one CRLF', async ({ page }) => {
  const source = '901200 α\rX\nβ 901200\n5002009901200020200';
  await open(page, source);
  await expect(page.locator('.cm-line')).toHaveCount(4);
  await page.locator('.cm-line').nth(1).click();
  await page.keyboard.press('Home');
  await page.keyboard.press('Delete');
  const edited = source.replace('X', '');
  expect(await savedSource(page)).toBe(edited);
  await expect(page.locator('.cm-line')).toHaveCount(3);
  await debug(page);
  await expect(page.locator('.execution-range')).toHaveText('5002009901200');
  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await expect(page.locator('.cm-line')).toHaveCount(4);
  await redo(page);
  expect(await savedSource(page)).toBe(edited);
  await expect(page.locator('.cm-line')).toHaveCount(3);

  // A subsequent edit must still map from the visible line to the right raw offset.
  await page.locator('.cm-line').nth(1).click();
  await page.keyboard.press('Home');
  await page.keyboard.insertText('Z');
  expect(await savedSource(page)).toBe(edited.replace('β', 'Zβ'));
});

test('line comments span bare CR but terminate at CRLF or LF, matching the parser', async ({ page }) => {
  const source = '900200 あ😀\r5002009909200\r\n' +
    '900200 5002009908200\r020200\n5002009901200020200';
  await open(page, source);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('pre')).toHaveText('1');
  await expect(page.locator('.syntax-op')).toHaveText(['500', '020']);
  await expect(page.locator('.cm-line').nth(1).locator('.syntax-comment')).toHaveText('5002009909200');
  await expect(page.locator('.cm-line').nth(3).locator('.syntax-comment')).toHaveText('020200');
  await debug(page);
  await expect(page.locator('.debug-op')).toHaveText(['500', '020']);
  await expect(page.locator('.execution-range')).toHaveText('5002009901200');

  // Remove the real LF before the executable instructions. The comment now
  // extends to EOF, and undo must restore both the LF and syntax.
  await page.locator('.cm-line').nth(4).click();
  await page.keyboard.press('Home');
  await page.keyboard.press('Backspace');
  await expect(page.locator('.syntax-op')).toHaveCount(0);
  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await expect(page.locator('.syntax-op')).toHaveText(['500', '020']);
});

test('a CR-only comment extends to EOF, even over apparent opcodes', async ({ page }) => {
  const source = '900200 comment\r5002009901200020200\r000200';
  await open(page, source);
  await expect(page.locator('.cm-line')).toHaveCount(3);
  await expect(page.locator('.syntax-op')).toHaveCount(0);
  await expect(page.locator('.cm-line').nth(2).locator('.syntax-comment')).toHaveText('000200');
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('pre')).toBeEmpty();
  expect(await savedSource(page)).toBe(source);
});

test('replacing a bare CR with the preferred LF updates syntax and debugger even when visible text is unchanged', async ({ page }) => {
  const source = '901200 block 901200\n900200 α\r5002009901200020200';
  await open(page, source);
  await expect(page.locator('.syntax-op')).toHaveCount(0);
  await debug(page);
  await expect(status(page)).toHaveAttribute('data-status', 'paused');
  await expect(page.locator('.debug-op')).toHaveCount(0);
  await page.locator('.cm-line').nth(1).click();
  await page.keyboard.press('End');
  await page.keyboard.press('Shift+ArrowRight');
  await page.keyboard.press('Enter');
  const edited = source.replace('\r', '\n');
  expect(await savedSource(page)).toBe(edited);
  await expect(page.locator('.cm-line')).toHaveCount(3);
  await expect(page.locator('.syntax-op')).toHaveText(['500', '020']);
  await run(page);
  await expect(status(page)).toHaveAttribute('data-status', 'done');
  await expect(page.locator('pre')).toHaveText('1');
  await debug(page);
  await expect(page.locator('.debug-op')).toHaveText(['500', '020']);

  await undo(page);
  expect(await savedSource(page)).toBe(source);
  await expect(page.locator('.syntax-op')).toHaveCount(0);
  await expect(page.locator('.debug-op')).toHaveCount(0);
  await expect(page.locator('.execution-range')).toHaveCount(0);
  await redo(page);
  expect(await savedSource(page)).toBe(edited);
  await expect(page.locator('.syntax-op')).toHaveText(['500', '020']);

  // Once all endings are LF, ordinary newline changes still need to undo
  // and redo without losing the older mixed-ending history event.
  await page.locator('.cm-line').nth(2).click();
  await page.keyboard.press('Home');
  await page.keyboard.press('Enter');
  expect(await savedSource(page)).toBe(edited.replace('\n500', '\n\n500'));
  await undo(page);
  expect(await savedSource(page)).toBe(edited);
  await undo(page);
  expect(await savedSource(page)).toBe(source);
});
