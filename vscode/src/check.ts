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
  // One-based position in the encoded source bytes, zero for CLI-level errors.
  readonly position: number;
  readonly message: string;
}

export interface SourceEncoding {
  readonly name: string;
  readonly encode: (text: string) => Uint8Array | PromiseLike<Uint8Array>;
  readonly decode: (bytes: Uint8Array) => string | PromiseLike<string>;
  // For a clean file, confirm that the editor did not normalize/replace bytes.
  readonly savedBytes?: Uint8Array;
}

export class SourceEncodingError extends Error {}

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
  return rangeAt(source, code, start);
}

function rangeAt(source: string, code: string, start: number): TextOffsets {
  const char = source.codePointAt(start);
  if (char === undefined || char === 10 || char === 13) return { start, end: start };
  const width = diagnosticWidths[code] ?? (char > 0xffff ? 2 : 1);
  return { start, end: Math.min(start + width, source.length) };
}

// Encode only at Unicode scalar boundaries, using the same encoding as the
// complete buffer. Binary search maps even a byte inside a multibyte character
// (or a BOM) back to its first UTF-16 code unit.
export async function encodedDiagnosticOffsets(source: string, diagnostic: CliDiagnostic,
    encoding: SourceEncoding, signal: AbortSignal): Promise<TextOffsets | undefined> {
  const { code, position } = diagnostic;
  if (!Number.isSafeInteger(position) || position < 1) return undefined;
  if (encoding.name === 'utf8') return diagnosticOffsets(source, diagnostic);
  const bytes = await encoding.encode(source);
  signal.throwIfAborted();
  const target = position - 1;
  if (target > bytes.length) return undefined;
  if (target === bytes.length) return rangeAt(source, code, source.length);
  const boundaries = [0];
  let offset = 0;
  for (const char of source) {
    offset += char.length;
    boundaries.push(offset);
  }
  let low = 0;
  let high = boundaries.length - 1;
  while (low < high) {
    const mid = Math.floor((low + high + 1) / 2);
    const prefix = await encoding.encode(source.slice(0, boundaries[mid]!));
    signal.throwIfAborted();
    if (prefix.length <= target) low = mid;
    else high = mid - 1;
  }
  return rangeAt(source, code, boundaries[low]!);
}

async function sourceBytes(source: string, encoding: SourceEncoding | undefined,
    signal: AbortSignal): Promise<Uint8Array> {
  if (!encoding) return Buffer.from(source, 'utf8');
  let bytes: Uint8Array;
  let decoded: string;
  try {
    bytes = await encoding.encode(source);
    signal.throwIfAborted();
    // VS Code's text decoder may reject a buffer containing NUL as binary.
    // For UTF-8 (with or without BOM), compare the actual decoded bytes.
    if (encoding.name === 'utf8') {
      decoded = Buffer.from(bytes).toString('utf8');
    } else if (encoding.name === 'utf8bom' && Buffer.from(bytes.subarray(0, 3)).equals(Buffer.from([0xef, 0xbb, 0xbf]))) {
      decoded = Buffer.from(bytes.subarray(3)).toString('utf8');
    } else {
      try {
        decoded = await encoding.decode(bytes);
      } catch (error) {
        signal.throwIfAborted();
        if (!source.includes('\0') || !bytes.includes(0)) throw error;
        // Verify the other characters are losslessly encodable with a text-only
        // probe. Pass the original (invalid) bytes to the CLI, never the probe.
        const probe = source.replace(/\0/g, '0');
        const probeBytes = await encoding.encode(probe);
        signal.throwIfAborted();
        if (await encoding.decode(probeBytes) !== probe) {
          throw new SourceEncodingError(`文字コード ${encoding.name} で文書を損失なく保存できません。文字コードを確認してください。`);
        }
        // Confirm the substitution changed precisely the raw NUL bytes.
        let replaced = 0;
        if (bytes.length !== probeBytes.length) throw error;
        for (let i = 0; i < bytes.length; i++) {
          if (bytes[i] === probeBytes[i]) continue;
          if (bytes[i] !== 0 || probeBytes[i] !== 0x30) throw error;
          replaced++;
        }
        if (replaced !== (source.match(/\0/g)?.length ?? 0)) throw error;
        decoded = source;
      }
    }
  } catch (error) {
    signal.throwIfAborted();
    if (error instanceof SourceEncodingError) throw error;
    throw new SourceEncodingError(`文字コード ${encoding.name} の変換に失敗しました。`, { cause: error });
  }
  // A lossy encoding would otherwise report success against different text.
  if (decoded !== source) {
    throw new SourceEncodingError(`文字コード ${encoding.name} で文書を損失なく保存できません。文字コードを確認してください。`);
  }
  signal.throwIfAborted();
  if (encoding.savedBytes && !Buffer.from(bytes).equals(encoding.savedBytes)) {
    throw new SourceEncodingError('保存済みファイルとエディタのバイト列が一致しません。文字コードや改行を確認してください。');
  }
  return bytes;
}

export function cliExecutable(setting: unknown): string {
  if (typeof setting !== 'string') throw new Error('Charless CLI の絶対パスを指定してください。');
  const cli = setting.trim();
  if (!cli) return process.platform === 'win32' ? '63.exe' : '63';
  if (!isAbsolute(cli)) throw new Error('Charless CLI の絶対パスを指定してください。');
  return cli;
}

export async function checkSource(setting: unknown, source: string, signal: AbortSignal,
    encoding?: SourceEncoding): Promise<CliDiagnostic | undefined> {
  const cli = cliExecutable(setting);
  signal.throwIfAborted();
  const bytes = await sourceBytes(source, encoding, signal);
  signal.throwIfAborted();
  const cwd = await fs.mkdtemp(join(tmpdir(), 'charless-vscode-'));
  const input = join(cwd, 'buffer.63');
  try {
    await fs.writeFile(input, bytes, { signal });
    let output: { stdout: string; stderr: string };
    try {
      signal.throwIfAborted();
      const pending = exec(cli, ['63', input], {
        cwd, encoding: 'utf8', shell: false, windowsHide: true, timeout: 5000, killSignal: 'SIGKILL', maxBuffer: 65536,
      });
      // execFile's killSignal controls its timeout, not the AbortSignal
      // forwarded to spawn. Cancel explicitly so a CLI ignoring SIGTERM
      // cannot survive an edit or close. Wait for the child before cleanup.
      const abort = () => {
        pending.child.stdout?.destroy();
        pending.child.stderr?.destroy();
        pending.child.kill('SIGKILL');
      };
      signal.addEventListener('abort', abort, { once: true });
      try {
        if (signal.aborted) abort();
        output = await pending;
        signal.throwIfAborted();
      } finally {
        signal.removeEventListener('abort', abort);
      }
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
