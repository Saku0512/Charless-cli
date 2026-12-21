import { execFile, spawn, type ChildProcess } from 'node:child_process';
import fs from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { isAbsolute, join } from 'node:path';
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

async function terminateCheck(child: ChildProcess): Promise<void> {
  if (child.pid === undefined) return;
  if (process.platform !== 'win32') {
    // The child is the leader of a private POSIX process group. This also
    // reaches wrapper descendants that inherited its group after it exited.
    try {
      process.kill(-child.pid, 'SIGKILL');
      return;
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === 'ESRCH') return;
    }
  } else if (child.exitCode === null && child.signalCode === null) {
    // On Windows, kill the tree *before* killing the root. Resolve taskkill
    // from the system directory, never the workspace/PATH or a shell.
    const root = process.env['SystemRoot'];
    const taskkill = join(root && isAbsolute(root) ? root : 'C:\\Windows', 'System32', 'taskkill.exe');
    await new Promise<void>((resolve) => {
      execFile(taskkill, ['/T', '/F', '/PID', String(child.pid)], {
        windowsHide: true, timeout: 2000, shell: false,
      }, () => resolve());
    });
  }
  // Fallback if the group or native tree termination is unavailable.
  if (child.exitCode === null && child.signalCode === null) {
    child.kill('SIGKILL');
  }
}

interface CheckOutput {
  readonly stdout: string;
  readonly stderr: string;
  readonly code: number | null;
  readonly stopped?: 'abort' | 'timeout' | 'overflow';
}

function runCheck(cli: string, input: string, cwd: string, signal: AbortSignal): Promise<CheckOutput> {
  return new Promise((resolve, reject) => {
    const child = spawn(cli, ['63', input], {
      cwd, shell: false, windowsHide: true,
      detached: process.platform !== 'win32',
      stdio: ['ignore', 'pipe', 'pipe'],
    });
    const stdout: Buffer[] = [];
    const stderr: Buffer[] = [];
    let stopped: CheckOutput['stopped'];
    let stopping: Promise<void> | undefined;
    let failure: Error | undefined;
    const stop = (reason: NonNullable<CheckOutput['stopped']>) => {
      if (stopped) return;
      stopped = reason;
      stopping = terminateCheck(child).catch((error: Error) => { failure = error; })
        .finally(() => {
          child.stdout.destroy();
          child.stderr.destroy();
        });
    };
    function collect(chunks: Buffer[]): (chunk: Buffer) => void {
      let size = 0;
      return (chunk) => {
        if (stopped) return;
        size += chunk.length;
        if (size > 65536) stop('overflow');
        else chunks.push(chunk);
      };
    }
    child.stdout.on('data', collect(stdout));
    child.stderr.on('data', collect(stderr));
    child.on('error', (error) => { failure = error; });
    const abort = () => stop('abort');
    const timer = setTimeout(() => stop('timeout'), 5000);
    signal.addEventListener('abort', abort, { once: true });
    child.once('close', (code) => {
      clearTimeout(timer);
      signal.removeEventListener('abort', abort);
      // Keep the temporary input until both the child and any tree-kill
      // command have closed. Do not publish partial output after a stop.
      void Promise.resolve(stopping).then(() => {
        if (failure) reject(failure);
        else resolve({ stdout: Buffer.concat(stdout).toString('utf8'),
          stderr: Buffer.concat(stderr).toString('utf8'), code, ...(stopped ? { stopped } : {}) });
      });
    });
    if (signal.aborted) abort();
  });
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
    let output: CheckOutput;
    try {
      signal.throwIfAborted();
      output = await runCheck(cli, input, cwd, signal);
      signal.throwIfAborted();
    } catch (error) {
      signal.throwIfAborted();
      if ((error as NodeJS.ErrnoException)?.code === 'ENOENT') {
        throw new Error('Charless CLI が見つかりません。実行ファイルのパスを設定してください。');
      }
      throw new Error('Charless CLI を使った構文検査に失敗しました。実行ファイルとバージョンを確認してください。');
    }
    if (output.stopped === 'timeout') throw new Error('Charless CLI の構文検査が時間内に終了しませんでした。');
    if (!output.stopped && output.code === 1 && output.stdout === '') {
      const diagnostic = checkFailure(output.stderr);
      if (diagnostic) return diagnostic;
    }
    if (output.stopped || output.code !== 0) {
      throw new Error('Charless CLI を使った構文検査に失敗しました。実行ファイルとバージョンを確認してください。');
    }
    if (output.stdout || output.stderr) throw new Error('Charless CLI が予期しない出力を返しました。');
    return undefined;
  } finally {
    // Other processes can hold the input open after the CLI exits.
    await fs.rm(cwd, { recursive: true, force: true, maxRetries: 3 }).catch(() => {});
  }
}
