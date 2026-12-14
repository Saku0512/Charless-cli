import { defineConfig } from '@playwright/test';

const host = 'http://127.0.0.1:4173';
const path = process.env.BASE_PATH ?? '/Charless-cli';

export default defineConfig({
  testDir: 'tests',
  use: {
    baseURL: host + path + '/',
    launchOptions: { executablePath: process.env.CHROMIUM_PATH },
  },
  webServer: {
    command: 'npm run preview -- --host 127.0.0.1 --port 4173 --strictPort',
    url: host + path + '/',
  },
});
