'use strict';

const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { access, copyFile, mkdir, mkdtemp, readdir, rm, writeFile } = require('node:fs/promises');
const { tmpdir } = require('node:os');
const { dirname, join, resolve } = require('node:path');
const { downloadAndUnzipVSCode, resolveCliPathFromVSCodeExecutablePath, runTests } =
  require('@vscode/test-electron');

async function main() {
  const root = resolve(__dirname, '..');
  const cli = resolve(process.env.CHARLESS_TEST_CLI || join(root, '../build/vm/63'));
  const vsix = join(root, 'charless.vsix');
  await access(cli);
  await access(vsix);
  const executable = process.env.VSCODE_EXECUTABLE || await downloadAndUnzipVSCode('1.151.0');
  const directory = await mkdtemp(join(tmpdir(), 'charless-vscode-test-'));
  const extensions = join(directory, 'extensions');
  const workspace = join(directory, 'workspace');
  const userData = join(directory, 'profile');
  const profile = ['--user-data-dir=' + userData, '--extensions-dir=' + extensions];
  try {
    await mkdir(workspace);
    await mkdir(join(userData, 'User'), { recursive: true });
    await writeFile(join(userData, 'User/settings.json'), JSON.stringify({
      'chat.disableAIFeatures': true,
      'workbench.startupEditor': 'none',
    }));
    await copyFile(join(root, 'sample.63'), join(workspace, 'sample.63'));
    const install = [...profile, '--install-extension', vsix];
    if (process.platform === 'win32') {
      execFileSync(executable, [join(dirname(executable), 'resources/app/out/cli.js'), ...install], {
        env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' }, stdio: 'inherit', timeout: 30000,
      });
    } else {
      execFileSync(resolveCliPathFromVSCodeExecutablePath(executable), install, {
        stdio: 'inherit', timeout: 30000,
      });
    }
    const installed = (await readdir(extensions)).find((name) => name.startsWith('saku0512.charless-'));
    assert(installed, 'VSIX was not installed into the test profile');
    const extensionDevelopmentPath = join(extensions, installed);
    await runTests({
      vscodeExecutablePath: executable,
      extensionDevelopmentPath,
      extensionTestsPath: join(__dirname, 'installed.js'),
      launchArgs: [...profile, '--disable-telemetry', '--disable-gpu', workspace],
      extensionTestsEnv: {
        ELECTRON_RUN_AS_NODE: undefined,
        CHARLESS_TEST_CLI: cli,
        CHARLESS_TEST_EXTENSION: extensionDevelopmentPath,
      },
    });
  } finally {
    await rm(directory, { recursive: true, force: true, maxRetries: 5 });
  }
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
