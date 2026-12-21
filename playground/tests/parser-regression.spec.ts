import { expect, test } from '@playwright/test';

test('out-of-range PRINT_STRING bytes are rejected before execution', async ({ page }) => {
  await page.goto('./');
  await expect(page.locator('.status')).toHaveAttribute('data-status', 'done');
  await page.locator('input[type=file]').setInputFiles({
    name: 'invalid-byte.63', mimeType: 'text/plain',
    buffer: Buffer.from('0102002652000102003256200'),
  });
  await expect(page.locator('.editor h2')).toHaveText('invalid-byte.63');
  await page.getByRole('button', { name: '実行', exact: true }).click();
  await expect(page.locator('.status')).toHaveAttribute('data-status', 'error');
  await expect(page.getByRole('alert')).toContainText('306401020');
  await expect(page.locator('pre')).toHaveText('');
});
