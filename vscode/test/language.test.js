'use strict';

const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { readFileSync } = require('node:fs');
const { mkdtemp, rm, writeFile } = require('node:fs/promises');
const { tmpdir } = require('node:os');
const { join, resolve } = require('node:path');
const test = require('node:test');
const { completionRange, instructionSnippet, instructions, scan } = require('../src/language');
const { checkSource, diagnosticOffsets, parseDiagnostic } = require('../src/check');
const messages = require('../src/errors.json');

const root = resolve(__dirname, '../..');
const cli = resolve(process.env.CHARLESS_TEST_CLI || join(root, 'build/vm/63'));

test('命令名とエラーの説明がCLIと仕様書に揃っている', () => {
  const tokenizer = readFileSync(join(root, 'src/tokenizer.c'), 'utf8');
  const names = [...tokenizer.matchAll(/case (\d+): return "([A-Z_]+)";/g)]
    .map(([, opcode, name]) => [opcode.padStart(3, '0'), name]);
  assert.deepEqual(instructions.map(([opcode, name]) => [opcode, name]), names);
  const table = readFileSync(join(root, 'docs/errors.md'), 'utf8');
  assert.deepEqual(messages, Object.fromEntries([...table.matchAll(/^\| `(\d{4})` \| ([^|]+) \|/gm)]
    .map(([, code, description]) => [code, description])));
});

test('連続命令、数値、長さ付きデータ、複数行コメントを走査する', () => {
  const source = '900200 日本語🐈\r\n901200\r\n020200\r\n901200' +
    '010200320039902002102005002009909901200020200000';
  const actual = scan(source).tokens.map(({ start, end, type }) => [type, source.slice(start, end)]);
  assert.deepEqual(actual, [
    ['comment', '900200 日本語🐈\r'], ['comment', '901200\r\n020200\r\n901200'],
    ['keyword', '010'], ['operator', '200'], ['string', '32003990'], ['operator', '200'],
    ['keyword', '210'], ['operator', '200'],
    ['keyword', '500'], ['operator', '200'], ['macro', '990'], ['number', '9901'], ['operator', '200'],
    ['keyword', '020'], ['operator', '200'], ['keyword', '000'],
  ]);
});

test('補完で置換する範囲を、連結した命令や引数と区別する', () => {
  const at = (source, offset = source.length) => completionRange(scan(source), offset);
  assert.deepEqual(at('02020050'), { start: 6, end: 8 });
  assert.deepEqual(at('0202005002009901200020200', 8), {
    start: 6, end: 19, opcodeEnd: 9, instruction: instructions.find(([opcode]) => opcode === '500'),
  });
  assert.deepEqual(at('0202005002009901200', 6), { start: 6, end: 6 });
  assert.deepEqual(at('020200'), { start: 6, end: 6 });
  assert.deepEqual(at('901200x901200'), { start: 13, end: 13 });
  for (const [source, offset] of [
    ['0102003200399', 10], ['500200990123', 12], ['500200', 6],
    ['900200 020', 10], ['901200\n500200', 13],
  ]) assert.equal(at(source, offset), undefined);
});

test('全命令の補完結果をCLIの命令一覧で検証する', async () => {
  const cwd = await mkdtemp(join(tmpdir(), 'charless-snippets-'));
  const sample = join(cwd, 'all.63');
  try {
    const source = instructions.map(instructionSnippet)
      .map((snippet) => snippet.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, ''));
    assert(source.every((line) => /^\d+$/.test(line)));
    await writeFile(sample, source.join('\n'));
    const listing = execFileSync(cli, ['64', sample], { encoding: 'utf8', timeout: 5000 });
    assert.deepEqual(listing.trim().split(/\r?\n/).map((line) => line.split(/\s+/)[1]),
      instructions.map(([, name]) => name));
  } finally {
    await rm(cwd, { recursive: true, force: true });
  }
});

test('CLI の数値診断を分割し、UTF-8 バイト位置を編集範囲に変換する', async () => {
  const prefix = '900200 日本語🐈\r\n210200';
  const source = prefix + '999200';
  const signal = new AbortController().signal;
  const diagnosis = await checkSource(cli, source, signal);
  assert.deepEqual(diagnosis, {
    raw: '4000999' + (Buffer.byteLength(prefix) + 1),
    code: '4000', opcode: '999', position: Buffer.byteLength(prefix) + 1, message: messages['4000'],
  });
  assert.deepEqual(diagnosticOffsets(source, diagnosis), { start: prefix.length, end: prefix.length + 3 });
  const incomplete = prefix + '500';
  assert.deepEqual(diagnosticOffsets(incomplete, await checkSource(cli, incomplete, signal)),
    { start: incomplete.length, end: incomplete.length });
  assert.deepEqual(diagnosticOffsets('🐈', parseDiagnostic('30010001\r\n')), { start: 0, end: 2 });
  assert.deepEqual(diagnosticOffsets('🐈', parseDiagnostic('30010002')), { start: 0, end: 2 });
  assert.deepEqual(diagnosticOffsets(source, parseDiagnostic('20010000')), { start: 0, end: source.length });
  assert.equal(diagnosticOffsets(source, parseDiagnostic('30010009999')), undefined);
  assert.equal(parseDiagnostic('40009991\nCLI message'), undefined);
});

test('構文検査は入力待ち、無限ループ、実行時エラーのある命令を実行しない', async () => {
  for (const text of ['101200', '7002009900200', '020200']) {
    assert.equal(await checkSource(cli, text, new AbortController().signal), undefined);
  }
});

test('VSIXに含むサンプルは構文検査に通り、連結した命令を実行できる', async () => {
  const sample = join(root, 'vscode/sample.63');
  const source = readFileSync(sample, 'utf8');
  assert.equal(await checkSource(cli, source, new AbortController().signal), undefined);
  const output = execFileSync(cli, ['72', sample], { encoding: 'utf8', timeout: 5000 });
  assert.equal(output.replace(/\r\n/g, '\n'), 'ab\n9901\n');
});

test('CLI が見つからないときはツールの失敗として返す', async () => {
  await assert.rejects(checkSource(join(root, 'does-not-exist', '63'), '999',
    new AbortController().signal), /CLI が見つかりません/);
});
