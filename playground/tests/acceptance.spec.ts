import { test, expect } from '@playwright/test';
import { readFileSync } from 'node:fs';

// Independent expected values shared by the CLI and the actual Wasm UI.
// These are finite inputs (not EOF errors: an interactive VM waits for input).
type Vector = {
  name: string;
  stdin: string;
  stdout: string;
  diagnostic?: string;
} & ({ file: string } | { source: string });
const fixtures = new URL('../../tests/', import.meta.url);
const vectors: Vector[] = JSON.parse(readFileSync(new URL('acceptance_cases.json', fixtures), 'utf8'));

for (const vector of vectors) {
  test(`CLI/Web acceptance: ${vector.name}`, async ({ page }) => {
    await page.goto('./');
    await expect(page.locator('.status')).toHaveAttribute('data-status', 'done');
    const buffer = 'file' in vector ? readFileSync(new URL(vector.file, fixtures)) : Buffer.from(vector.source);
    await page.locator('input[type=file]').setInputFiles({
      name: vector.name + '.63', mimeType: 'text/plain', buffer,
    });
    await expect(page.locator('.editor h2')).toHaveText(vector.name + '.63');
    await expect(page.locator('.status')).toHaveAttribute('data-status', 'ready');
    await page.getByLabel('標準入力', { exact: true }).fill(vector.stdin);
    await page.getByRole('button', { name: '実行', exact: true }).click();
    await expect(page.locator('.status')).toHaveAttribute('data-status', vector.diagnostic ? 'error' : 'done');
    // textContent (not toHaveText) preserves leading/trailing whitespace.
    expect(await page.getByLabel('実行結果').textContent()).toBe(vector.stdout);
    if (vector.diagnostic) {
      await expect(page.getByRole('alert').locator('strong')).toHaveText(vector.diagnostic);
    } else {
      await expect(page.getByRole('alert')).toHaveCount(0);
    }
  });
}
