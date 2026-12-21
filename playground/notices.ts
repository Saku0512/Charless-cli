// Preserve the existing notices (including non-JavaScript font assets) and
// discover additional dependencies from the actual client and worker bundles.
// Do not rely on a hand-maintained list of transitive JS dependencies.
import { existsSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import type { Plugin, Rolldown } from 'vite';

const legacy = [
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
];
const requiredAssets = new Set(legacy.slice(0, 2));

// Use the nearest installed package to support nested copies/versions of
// transitive libraries. Vite's asset source names may be relative to its root.
function packageDirectory(id: string): string | null {
  const path = resolve(id.replace(/^\0/, '').split('?')[0]!).replaceAll('\\', '/');
  const marker = '/node_modules/';
  const start = path.lastIndexOf(marker);
  if (start < 0) return null;
  const components = path.slice(start + marker.length).split('/');
  const depth = components[0]?.startsWith('@') ? 2 : 1;
  if (components.length < depth) throw new Error('Invalid bundled module path: ' + id);
  return resolve(path.slice(0, start + marker.length) + components.slice(0, depth).join('/'));
}

function collect(bundle: Rolldown.OutputBundle, packages: Set<string>): void {
  const add = (id: string) => {
    const directory = packageDirectory(id);
    if (directory) packages.add(directory);
  };
  for (const item of Object.values(bundle)) {
    if (item.type === 'chunk') {
      for (const [id, module] of Object.entries(item.modules)) {
        if (module.renderedLength > 0) add(id);
      }
    } else {
      for (const id of item.originalFileNames) add(id);
    }
  }
}

function licenseText(directory: string, name: string): string {
  const path = [
    'LICENSE', 'LICENSE.md', 'LICENSE.txt', 'LICENSE-MIT',
    'license', 'license.md', 'license.txt', 'license-mit',
    'License', 'License.md', 'License.txt',
  ].map((file) => resolve(directory, file)).find(existsSync);
  if (!path) throw new Error('Missing license for ' + name);
  const license = readFileSync(path, 'utf8');
  if (!license.trim()) throw new Error('Empty license for ' + name);
  return license;
}

export function bundleNotices(): { client: Plugin; worker: () => Plugin } {
  const workers = new Set<string>();
  return {
    worker: () => ({
      name: 'charless-worker-notices',
      apply: 'build',
      enforce: 'post',
      generateBundle(_options, bundle) {
        collect(bundle, workers);
      },
    }),
    client: {
      name: 'charless-client-notices',
      apply: 'build',
      applyToEnvironment(environment) { return environment.name === 'client'; },
      enforce: 'post',
      generateBundle(_options, bundle) {
        const discovered = new Set(workers);
        collect(bundle, discovered);
        const packages = new Map<string, string>();
        // Keep the previous ordering and content for installed dependencies.
        for (const name of legacy) {
          const dir = resolve('node_modules', name);
          if (requiredAssets.has(name) || existsSync(dir)) packages.set(dir, name);
        }
        for (const dir of [...discovered].sort()) {
          if (packages.has(dir)) continue;
          const manifest = JSON.parse(readFileSync(resolve(dir, 'package.json'), 'utf8'));
          if (typeof manifest.name !== 'string' || !manifest.name) {
            throw new Error('Missing package name for ' + dir);
          }
          packages.set(dir, manifest.name);
        }
        let notices = readFileSync('../LICENSE', 'utf8');
        for (const [dir, name] of packages) {
          notices += '\n\n' + name + '\n\n' + licenseText(dir, name);
        }
        this.emitFile({ type: 'asset', fileName: 'THIRD-PARTY-NOTICES.txt', source: notices });
      },
    },
  };
}
