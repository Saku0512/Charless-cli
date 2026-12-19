'use strict';

const { execFile } = require('node:child_process');
const { mkdtemp, rm, writeFile } = require('node:fs/promises');
const { tmpdir } = require('node:os');
const { isAbsolute, join } = require('node:path');
const { promisify } = require('node:util');
const messages = require('./errors.json');

const exec = promisify(execFile);
const diagnosticWidths = { '3901': 6, '4000': 3, '4700': 3 };

function parseDiagnostic(stderr) {
  const match = /^(\d{4})(\d{3})(\d+)$/.exec(stderr.trim());
  if (!match) return undefined;
  const [raw, code, opcode, byte] = match;
  const position = Number(byte);
  if (!Number.isSafeInteger(position)) return undefined;
  return { raw, code, opcode, position, message: messages[code] ?? 'Charless の構文検査エラー' };
}

function diagnosticOffsets(source, { code, position }) {
  if (position === 0) return { start: 0, end: source.length };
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

async function checkSource(cli, source, signal) {
  if (!/^[^/\\]+$/.test(cli) && !isAbsolute(cli)) {
    throw new Error('Charless CLI の絶対パスを指定してください。');
  }
  signal.throwIfAborted();
  const cwd = await mkdtemp(join(tmpdir(), 'charless-vscode-'));
  const input = join(cwd, 'buffer.63');
  try {
    await writeFile(input, source, { encoding: 'utf8', signal });
    let output;
    try {
      output = await exec(cli, ['63', input], {
        cwd, signal, shell: false, windowsHide: true, timeout: 5000, maxBuffer: 65536,
      });
    } catch (error) {
      signal.throwIfAborted();
      if (error.code === 'ENOENT') throw new Error('Charless CLI が見つかりません。実行ファイルのパスを設定してください。');
      if (error.code === 1 && !error.stdout) {
        const diagnostic = parseDiagnostic(error.stderr);
        if (diagnostic) return diagnostic;
      }
      if (error.killed) throw new Error('Charless CLI の構文検査が時間内に終了しませんでした。');
      throw new Error('Charless CLI を使った構文検査に失敗しました。実行ファイルとバージョンを確認してください。');
    }
    if (output.stdout || output.stderr) throw new Error('Charless CLI が予期しない出力を返しました。');
  } finally {
    await rm(cwd, { recursive: true, force: true, maxRetries: 3 });
  }
}

module.exports = { checkSource, diagnosticOffsets, parseDiagnostic };
