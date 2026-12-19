import { execFile } from 'node:child_process';
import fs from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { isAbsolute, join } from 'node:path';
import { promisify } from 'node:util';
import documentedErrors from './errors.json';
import type { TextOffsets } from './language';

interface CliDiagnostic {
  readonly raw: string;
  readonly code: string;
  readonly opcode: string;
  // One-based UTF-8 byte position, with zero for CLI-level errors.
  readonly position: number;
  readonly message: string;
}

const exec = promisify(execFile);
const messages: Readonly<Record<string, string>> = documentedErrors;
const diagnosticWidths: Readonly<Record<string, number>> = { '3901': 6, '4000': 3, '4700': 3 };
const positionedCheckErrors = new Set(['4000', '4700', '5256']);

export function parseDiagnostic(stderr: string): CliDiagnostic | undefined {
  const raw = stderr.trim();
  if (!/^\d{8,}$/.test(raw)) return undefined;
  const code = raw.slice(0, 4);
  const opcode = raw.slice(4, 7);
  const position = Number(raw.slice(7));
  if (!Number.isSafeInteger(position)) return undefined;
  return { raw, code, opcode, position, message: messages[code] ?? 'Charless の構文検査エラー' };
}

export function checkFailure(stderr: string): CliDiagnostic | undefined {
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

export function diagnosticOffsets(source: string, { code, position }: CliDiagnostic): TextOffsets | undefined {
  if (!Number.isSafeInteger(position) || position < 1) return undefined;
  const bytes = Buffer.from(source, 'utf8');
  let index = position - 1;
  if (index > bytes.length) return undefined;
  while (((bytes[index] ?? 0) & 0xc0) === 0x80) index--;
  const start = bytes.subarray(0, index).toString('utf8').length;
  const char = source.codePointAt(start);
  if (char === undefined || char === 10 || char === 13) return { start, end: start };
  const width = diagnosticWidths[code] ?? (char > 0xffff ? 2 : 1);
  return { start, end: Math.min(start + width, source.length) };
}

export function cliExecutable(setting: unknown): string {
  if (typeof setting !== 'string') throw new Error('Charless CLI の絶対パスを指定してください。');
  const cli = setting.trim();
  if (!cli) return process.platform === 'win32' ? '63.exe' : '63';
  if (!isAbsolute(cli)) throw new Error('Charless CLI の絶対パスを指定してください。');
  return cli;
}

export async function checkSource(setting: unknown, source: string, signal: AbortSignal): Promise<CliDiagnostic | undefined> {
  const cli = cliExecutable(setting);
  signal.throwIfAborted();
  const cwd = await fs.mkdtemp(join(tmpdir(), 'charless-vscode-'));
  const input = join(cwd, 'buffer.63');
  try {
    await fs.writeFile(input, source, { encoding: 'utf8', signal });
    let output: { stdout: string; stderr: string };
    try {
      output = await exec(cli, ['63', input], {
        cwd, signal, encoding: 'utf8', shell: false, windowsHide: true, timeout: 5000, maxBuffer: 65536,
      });
    } catch (error) {
      signal.throwIfAborted();
      if (typeof error === 'object' && error !== null) {
        if ('code' in error && error.code === 'ENOENT') {
          throw new Error('Charless CLI が見つかりません。実行ファイルのパスを設定してください。');
        }
        if ('code' in error && error.code === 1 && 'stdout' in error && error.stdout === '' &&
            'stderr' in error && typeof error.stderr === 'string') {
          const diagnostic = checkFailure(error.stderr);
          if (diagnostic) return diagnostic;
        }
        if ('killed' in error && error.killed === true) {
          throw new Error('Charless CLI の構文検査が時間内に終了しませんでした。');
        }
      }
      throw new Error('Charless CLI を使った構文検査に失敗しました。実行ファイルとバージョンを確認してください。');
    }
    if (output.stdout || output.stderr) throw new Error('Charless CLI が予期しない出力を返しました。');
    return undefined;
  } finally {
    // Other processes can hold the input open after the CLI exits.
    await fs.rm(cwd, { recursive: true, force: true, maxRetries: 3 }).catch(() => {});
  }
}
