import assert from 'node:assert/strict';
import { resolve } from 'node:path';
import { test } from 'node:test';
import { checkSource, encodedDiagnosticOffsets, parseDiagnostic, SourceEncodingError } from '../src/check';

const cli = resolve(process.env['CHARLESS_TEST_CLI'] || resolve(__dirname, '../../../build/vm/63'));
const signal = () => new AbortController().signal;
const bom = Buffer.from([0xef, 0xbb, 0xbf]);
const utf8bom = {
  name: 'utf8bom',
  encode: (source: string) => Buffer.concat([bom, Buffer.from(source, 'utf8')]),
  decode: (bytes: Uint8Array) => new TextDecoder('utf-8').decode(bytes),
};
// CP932 fixture with the actual bytes for the sole non-ASCII character in these cases.
const shiftjis = {
  name: 'shiftjis',
  encode: (source: string) => Buffer.concat([...source].map((char) =>
    char === 'あ' ? Buffer.from([0x82, 0xa0]) : Buffer.from(char, 'ascii'))),
  decode: (bytes: Uint8Array) => new TextDecoder('shift_jis').decode(bytes),
};

test('UTF-8 BOM 付きバイト列は CLI が返す BOM の診断を隠さない', async () => {
  assert.equal((await checkSource(cli, '020200', signal(), utf8bom))?.raw, '30010001');
});

test('Shift_JIS のコメントを含むジャンプは保存時のバイト位置で検査する', async () => {
  const prefix = '900200 あ\n';
  assert.equal(await checkSource(cli, prefix + '70020099010200', signal(), shiftjis), undefined);
  assert.equal((await checkSource(cli, prefix + '70020099011200', signal(), shiftjis))?.raw, '470070011');
});

test('保存時のエンコーディングで診断位置を UTF-16 に変換する', async () => {
  const parsed = parseDiagnostic('470070011');
  assert(parsed);
  assert.deepEqual(await encodedDiagnosticOffsets('900200 あ\n70020099011200', parsed, shiftjis, signal()),
    { start: 9, end: 12 });
  for (const raw of ['30010001', '30010002', '30010003', '30010004']) {
    const d = parseDiagnostic(raw);
    assert(d);
    assert.deepEqual(await encodedDiagnosticOffsets('020200', d, utf8bom, signal()), { start: 0, end: 1 });
  }
  for (const raw of ['30010001', '30010002']) {
    const d = parseDiagnostic(raw);
    assert(d);
    assert.deepEqual(await encodedDiagnosticOffsets('あ', d, shiftjis, signal()), { start: 0, end: 1 });
  }
  for (const [raw, expected] of [['30010004', { start: 0, end: 2 }],
    ['30010007', { start: 0, end: 2 }], ['30010008', { start: 2, end: 2 }],
    ['30010009', undefined]] as const) {
    const d = parseDiagnostic(raw);
    assert(d);
    assert.deepEqual(await encodedDiagnosticOffsets('🐈', d, utf8bom, signal()), expected);
  }
});

test('エンコードで情報が失われたり保存済みバイト列が異なるとき正常扱いしない', async () => {
  await assert.rejects(checkSource(cli, '900200 🐈', signal(), shiftjis), SourceEncodingError);
  await assert.rejects(checkSource(cli, '020200', signal(), {
    ...utf8bom, savedBytes: Buffer.from('020200'),
  }), SourceEncodingError);
  assert.equal(await checkSource(cli, '900200 あ\n70020099010200', signal(), {
    ...shiftjis, savedBytes: Buffer.from('3930303230302082a00a3730303230303939303130323030', 'hex'),
  }), undefined);
});

test('UTF-8 の NUL を CLI に渡し、実際の構文エラーを返す', async () => {
  const diagnosis = await checkSource(cli, '020200\0', signal(), {
    name: 'utf8',
    encode: (text) => Buffer.from(text, 'utf8'),
    decode: (bytes) => {
      if (bytes.includes(0)) throw new Error('binary content');
      return Buffer.from(bytes).toString('utf8');
    },
  });
  assert.equal(diagnosis?.raw, '30010007');
});

test('BOM 付き UTF-8 と Shift_JIS の NUL はデコーダのバイナリ判定に隠されない', async () => {
  for (const [encoding, source, expected] of [
    [utf8bom, '020200\0', '300100010'],
    [shiftjis, '900200 あ\0\n020200', '300100010'],
  ] as const) {
    const textOnly = {
      ...encoding,
      decode: (bytes: Uint8Array) => {
        if (bytes.includes(0)) throw new Error('Stream is binary but only text is accepted for decoding');
        return encoding.decode(bytes);
      },
    };
    const diagnosis = await checkSource(cli, source, signal(), textOnly);
    assert.equal(diagnosis?.raw, expected);
    assert(diagnosis);
    const nul = source.indexOf('\0');
    assert.deepEqual(await encodedDiagnosticOffsets(source, diagnosis, textOnly, signal()), { start: nul, end: nul + 1 });
    await assert.rejects(checkSource(cli, source, signal(), {
      ...textOnly, savedBytes: textOnly.encode(source.replace(/\0/g, '0')),
    }), SourceEncodingError);
    if (encoding.name === 'shiftjis') {
      await assert.rejects(checkSource(cli, '900200 🐈\0\n020200', signal(), textOnly), /損失なく保存/);
      assert.equal((await checkSource(cli, '900200 あ\0\0\n020200', signal(), textOnly))?.raw, expected);
    }
  }
});
