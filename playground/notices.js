// Include the project's license and the notices for bundled UI code and fonts.
import { readFile, writeFile } from 'node:fs/promises';
import { existsSync } from 'node:fs';

let notices = await readFile('../LICENSE', 'utf8');
for (const name of [
  '@fontsource-variable/inter',
  '@fontsource-variable/jetbrains-mono',
  '@codemirror/view',
  '@codemirror/commands',
  '@codemirror/state',
  '@codemirror/language',
  '@lezer/common',
  '@lezer/highlight',
  '@lezer/lr',
  '@marijn/find-cluster-break',
  'crelt',
  'style-mod',
  'w3c-keyname',
  '@lucide/svelte',
  'svelte',
  '@sveltejs/kit',
  '@tauri-apps/api',
]) {
  const dir = 'node_modules/' + name;
  if (!existsSync(dir)) continue;
  const path = ['LICENSE', 'LICENSE.md', 'LICENSE.txt', 'LICENSE-MIT']
    .map((file) => dir + '/' + file)
    .find(existsSync);
  if (!path) throw new Error('Missing license for ' + name);
  notices += '\n\n' + name + '\n\n' + (await readFile(path, 'utf8'));
}
await writeFile('build/THIRD-PARTY-NOTICES.txt', notices);
