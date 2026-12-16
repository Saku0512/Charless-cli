import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import { defineConfig } from 'vite';

function basePath(value = '/Charless-cli'): '' | `/${string}` {
  if (value === '') return '';
  if (!value.startsWith('/')) throw new Error('BASE_PATH must start with /');
  return `/${value.slice(1)}`;
}

export default defineConfig({
  plugins: [
    sveltekit({
      adapter: adapter(),
      paths: { base: basePath(process.env.BASE_PATH) },
    }),
  ],
  worker: { format: 'iife' },
});
