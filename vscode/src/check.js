'use strict';

const { execFile } = require('node:child_process');
const fs = require('node:fs/promises');
const { tmpdir } = require('node:os');
const { isAbsolute, join } = require('node:path');
const { promisify } = require('node:util');
const messages = require('./errors.json');

const exec = promisify(execFile);
const diagnosticWidths = { '3901': 6, '4000': 3, '4700': 3 };
const positionedCheckErrors = new Set(['4000', '4700', '5256']);

function parseDiagnostic(stderr) {
  const match = /^(\d{4})(\d{3})(\d+)$/.exec(stderr.trim());
  if (!match) return undefined;
  const [raw, code, opcode, byte] = match;
  const position = Number(byte);
  if (!Number.isSafeInteger(position)) return undefined;
  return { raw, code, opcode, position, message: messages[code] ?? 'Charless の構文検査エラー' };
}

function checkFailure(stderr) {
  const diagnostic = parseDiagnostic(stderr);
  if (!diagnostic) return undefined;
  const { code, position, raw, message } = diagnostic;
  if (position > 0 && (code.startsWith('3') || positionedCheckErrors.has(code))) return diagnostic;
  const detail = `Charless CLI の構文検査に失敗しました（${raw} ${message}）。`;
  if (code.startsWith('1')) {
    throw new Error(detail + ' `63 63` に対応する v1.1.0 以降の CLI を指定してください。');
  }
  throw new Error(detail);
}

function diagnosticOffsets(source, { code, position }) {
  if (position < 1) return undefined;
  const bytes = Buffer.from(source, 'utf8');
  let index = position - 1;
  if (index > bytes.length) return undefined;
  while (index < bytes.length && (bytes[index] & 0xc0) === 0x80) index--;
  const start = bytes.subarray(0, index).toString('utf8').length;
  const char = source.codePointAt(start);
  if (char === undefined || char === 10 || char === 13) return { start, end: start };
  const width = diagnosticWidths[code] ?? (char > 0xffff ? 2 : 1);
  return { start, end: Math.min(start + width, source.length) };
}

function cliExecutable(setting) {
  const cli = setting.trim();
  if (!cli) return process.platform === 'win32' ? '63.exe' : '63';
  if (!isAbsolute(cli)) throw new Error('Charless CLI の絶対パスを指定してください。');
  return cli;
}

async function checkSource(setting, source, signal) {
  const cli = cliExecutable(setting);
  signal.throwIfAborted();
  const cwd = await fs.mkdtemp(join(tmpdir(), 'charless-vscode-'));
  const input = join(cwd, 'buffer.63');
  try {
    await fs.writeFile(input, source, { encoding: 'utf8', signal });
    let output;
    try {
      output = await exec(cli, ['63', input], {
        cwd, signal, shell: false, windowsHide: true, timeout: 5000, maxBuffer: 65536,
      });
    } catch (error) {
      signal.throwIfAborted();
      if (error.code === 'ENOENT') throw new Error('Charless CLI が見つかりません。実行ファイルのパスを設定してください。');
      if (error.code === 1 && !error.stdout) {
        const diagnostic = checkFailure(error.stderr);
        if (diagnostic) return diagnostic;
      }
      if (error.killed) throw new Error('Charless CLI の構文検査が時間内に終了しませんでした。');
      throw new Error('Charless CLI を使った構文検査に失敗しました。実行ファイルとバージョンを確認してください。');
    }
    if (output.stdout || output.stderr) throw new Error('Charless CLI が予期しない出力を返しました。');
  } finally {
    // Other processes can hold the input open after the CLI exits.
    await fs.rm(cwd, { recursive: true, force: true, maxRetries: 3 }).catch(() => {});
  }
}

module.exports = { checkSource, diagnosticOffsets, parseDiagnostic, checkFailure, cliExecutable };
