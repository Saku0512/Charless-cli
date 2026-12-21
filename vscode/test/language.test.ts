import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { readFileSync, type PathLike } from 'node:fs';
import fs, { mkdtemp, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { test } from 'node:test';
import { completionEdits, completionRange, instructionSnippet, instructions, scan } from '../src/language';
import { checkSource, diagnosticOffsets, parseDiagnostic, checkFailure, cliExecutable } from '../src/check';
import messages from '../src/errors.json';

const root = resolve(__dirname, '../../..');
const cli = resolve(process.env['CHARLESS_TEST_CLI'] || join(root, 'build/vm/63'));

test('命令名とエラーの説明がCLIと仕様書に揃っている', () => {
  const tokenizer = readFileSync(join(root, 'src/tokenizer.c'), 'utf8');
  const names = [...tokenizer.matchAll(/case (\d+): return "([A-Z_]+)";/g)]
    .map(([, opcode, name]) => {
      assert(opcode && name);
      return [opcode.padStart(3, '0'), name];
    });
  assert.deepEqual(instructions.map(([opcode, name]) => [opcode, name]), names);
  const table = readFileSync(join(root, 'docs/errors.md'), 'utf8');
  assert.deepEqual(messages, Object.fromEntries([...table.matchAll(/^\| `(\d{4})` \| ([^|]+) \|/gm)]
    .map(([, code, description]) => {
      assert(code && description);
      return [code, description];
    })));
  // Every emitted public code must have a unique four-digit specification
  // entry and matching editor description, not merely matching text tables.
  const declared = [...readFileSync(join(root, 'src/diagnostic.h'), 'utf8')
    .matchAll(/ERR_\w+\s*=\s*(\d+)/g)].map(([, code]) => code);
  assert(declared.every((code) => /^\d{4}$/.test(code ?? '')));
  assert.deepEqual(declared.sort(), Object.keys(messages).sort());
  const spec = readFileSync(join(root, 'command-set.md'), 'utf8');
  const documented = [
    ...[...spec.matchAll(/^### `(\d{3})`:/gm)].map(([, opcode]) => opcode),
    ...[...spec.matchAll(/^\| `(\d{3})200` [A-Z_]+ \|/gm)].map(([, opcode]) => opcode),
  ];
  assert.deepEqual(documented.sort(), [...instructions.map(([opcode]) => opcode), '900', '901'].sort());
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
  const at = (source: string, offset = source.length) => completionRange(scan(source), offset);
  assert.deepEqual(at('02020050'), { start: 6, end: 8 });
  assert.deepEqual(at('0202005002009901200020200', 8), {
    start: 6, end: 19, opcodeEnd: 9, tail: { operand: 'number', needsSeparator: false },
  });
  assert.deepEqual(at('0202005002009901200', 6), { start: 6, end: 6 });
  assert.deepEqual(at('020200'), { start: 6, end: 6 });
  assert.deepEqual(at('901200x901200'), { start: 13, end: 13 });
  assert.deepEqual(at('900200 コメント', 0), { start: 0, end: 0 });
  assert.deepEqual(at('020200 900200 コメント', 7), { start: 7, end: 7 });
  assert.deepEqual(at('020200901200コメント901200', 6), { start: 6, end: 6 });
  assert.deepEqual(at('21900200 コメント', 2), { start: 0, end: 2 });
  for (const [source, offset] of [
    ['0102003200399', 10], ['500200990123', 12], ['500200', 6],
    ['900200 020', 10], ['901200\n500200', 13], ['PUSH', 4], ['加算', 2], ['PUSH50', 6],
  ] as const) assert.equal(at(source, offset), undefined);
});

test('部分入力の命令番号と予約語の境界を保つ', () => {
  const source = '502009901200020200';
  const syntax = scan(source);
  assert.deepEqual(syntax.tokens.map(({ start, end, type }) => [type, source.slice(start, end)]), [
    ['operator', '200'], ['macro', '990'], ['number', '1'], ['operator', '200'],
    ['keyword', '020'], ['operator', '200'],
  ]);
  assert.deepEqual(completionRange(syntax, 2), {
    start: 0, end: 12, opcodeEnd: 2, tail: { operand: 'number', needsSeparator: false },
  });
  assert.deepEqual(completionRange(scan('509901200'), 2), {
    start: 0, end: 9, opcodeEnd: 2, tail: { operand: 'number', needsSeparator: true },
  });
  assert.deepEqual(completionRange(scan('02200'), 2), {
    start: 0, end: 5, opcodeEnd: 2, tail: { operand: undefined, needsSeparator: false },
  });
  assert.deepEqual(completionRange(scan('01200297200210200'), 2), {
    start: 0, end: 11, opcodeEnd: 2, tail: { operand: 'string', needsSeparator: false },
  });
  for (const text of ['200', '990']) {
    for (const offset of [1, 2]) assert.equal(completionRange(scan(text), offset), undefined);
  }
  const halt = scan('00050');
  assert.deepEqual(completionRange(halt, 3), { start: 3, end: 3 });
  assert.deepEqual(completionRange(halt, 5), { start: 3, end: 5 });
  assert.deepEqual(completionRange(scan('010200200'), 9), { start: 9, end: 9 });
  assert.equal(completionRange(scan('500200990200'), 9), undefined);
});

test('未完の引数は命令テンプレートで置き換えられる', () => {
  for (const [source, offset] of [
    ['01200', 2], ['50200990', 2], ['50990', 2], ['500200990200', 3],
  ] as const) {
    assert.deepEqual(completionRange(scan(source), offset), { start: 0, end: source.length });
  }
  assert.deepEqual(completionRange(scan('01200200'), 2), {
    start: 0, end: 8, opcodeEnd: 2, tail: { operand: 'string', needsSeparator: false },
  });
});

test('部分入力した文字列命令の未終端の先読みは後続の命令を取り込まない', () => {
  const source = '012005002009901200';
  const syntax = scan(source);
  assert.deepEqual(syntax.tokens.map(({ start, end, type }) => [type, source.slice(start, end)]), [
    ['operator', '200'], ['keyword', '500'], ['operator', '200'], ['macro', '990'],
    ['number', '1'], ['operator', '200'],
  ]);
  for (const offset of [1, 2]) assert.deepEqual(completionRange(syntax, offset), { start: 0, end: 5 });
});

test('部分文字列命令の先読みが成功しても後続の命令とコメントを保持する', async () => {
  for (const [source, start, end, column, expected] of [
    ['01200210200', 0, 5, 1, '020200210200'],
    ['01200210200020200', 0, 5, 1, '020200210200020200'],
    ['02020001200210200', 6, 11, 7, '020200020200210200'],
    ['01200297210200', 0, 8, 1, '020200210200'],
    ['012003210200', 0, 6, 1, '020200210200'],
    ['01200900200 comment', 0, 5, 1, '020200900200 comment'],
    ['01200901200x901200', 0, 5, 1, '020200901200x901200'],
  ] as const) {
    const range = completionRange(scan(source), column);
    assert.deepEqual(range, { start, end }, source);
    const result = source.slice(0, range.start) + '020200' + source.slice(range.end);
    assert.equal(result, expected);
    assert.equal(await checkSource(cli, result, new AbortController().signal), undefined);
  }
  // Every complete opcode is a possible successor, including HALT without a separator.
  for (const instruction of instructions) {
    const suffix = instructionSnippet(instruction)
      .replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
    assert.deepEqual(completionRange(scan('01200' + suffix), 1), { start: 0, end: 5 }, suffix);
  }
  assert.deepEqual(completionRange(scan('01200000'), 1), { start: 0, end: 5 });
  // The same ambiguous suffix can still be edited as a successor.
  assert.deepEqual(completionRange(scan('01200210200'), 6), {
    start: 5, end: 11, opcodeEnd: 8, tail: { operand: undefined, needsSeparator: false },
  });
  // A complete PRINT_STRING opcode makes these same digits unambiguous.
  assert.deepEqual(completionRange(scan('010200210200'), 2), {
    start: 0, end: 12, opcodeEnd: 3, tail: { operand: 'string', needsSeparator: false },
  });
});

// Apply the replacement selected by the completion provider, not a hand-built
// corrected source. The CLI is the independent syntax/argument oracle.
function completedSource(source: string, caret: number, opcode: string, alternative = false): string {
  const edit = completionEdits(scan(source), caret).find((candidate) =>
    candidate.instruction[0] === opcode && Boolean(candidate.alternative) === alternative);
  assert(edit, source + ' @ ' + caret + ' / ' + opcode);
  return source.slice(0, edit.start) + edit.text.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '') +
    source.slice(edit.end);
}

test('部分文字列命令を元に戻す補完は完全な長さ付き引数を変更しない', async () => {
  for (const original of ['01020040001200', '0102003210200', '010200210200',
    '010200297298210200', '010200320040099200']) {
    assert.equal(await checkSource(cli, original, new AbortController().signal), undefined, original);
    const partial = original.slice(0, 2) + original.slice(3);
    const result = completedSource(partial, 2, '010');
    assert.equal(result, original, original);
    assert.equal(await checkSource(cli, result, new AbortController().signal), undefined, result);
  }
});

test('1桁まで削った文字列命令を復元しても元の引数が重複しない', async () => {
  for (const original of [
    '010200297298200', '010200210200', '010200200', '01020040001200',
    '01020010200020200', '0102009000000000200', '020200010200297298200210200',
  ]) {
    const start = original.startsWith('020200') ? 6 : 0;
    const partial = original.slice(0, start + 1) + original.slice(start + 3);
    const result = completedSource(partial, start + 1, '010');
    assert.equal(result, original, partial);
    assert.equal(await checkSource(cli, result, new AbortController().signal), undefined, result);
  }
});

test('代替境界が元の後続命令の途中に食い込む場合は採用しない', async () => {
  for (const [partial, original, converted] of [
    ['0120010200020200', '01020010200020200', '020200020200'],
    ['0120010200000200', '01020010200000200', '020200000200'],
    ['0120011200030200', '01020011200030200', '020200030200'],
    ['0120010200010200297298200', '01020010200010200297298200', '020200010200297298200'],
  ] as const) {
    assert.equal(await checkSource(cli, original, new AbortController().signal), undefined);
    for (const caret of [1, 2]) {
      assert.equal(completedSource(partial, caret, '010'), original);
      assert.equal(completionEdits(scan(partial), caret).some((edit) => edit.alternative), false, partial);
    }
    const actual = completedSource(partial, 1, '020');
    assert.equal(actual, converted);
    assert.equal(await checkSource(cli, actual, new AbortController().signal), undefined);
  }
});

test('範囲内の文字列を別命令に変換しても後続の逆アセンブルを維持する', async () => {
  for (const suffix of ['020200', '5002009901200', '000200', '020200\n210200', '020200901200900200 x901200']) {
    const original = '0102009000000255200' + suffix;
    const partial = original.slice(0, 2) + original.slice(3);
    const result = completedSource(partial, 1, '020');
    assert.equal(result, '020200' + suffix);
    const directory = await mkdtemp(join(tmpdir(), 'charless-boundary-'));
    try {
      const file = join(directory, 'sample.63');
      await writeFile(file, original);
      const before = execFileSync(cli, ['64', file], { encoding: 'utf8' }).trim().split(/\r?\n/);
      await writeFile(file, result);
      const after = execFileSync(cli, ['64', file], { encoding: 'utf8' }).trim().split(/\r?\n/);
      assert.deepEqual(after.slice(1).map((line) => line.replace(/^\d+\s+/, '')),
        before.slice(1).map((line) => line.replace(/^\d+\s+/, '')));
    } finally {
      await rm(directory, { recursive: true, force: true });
    }
  }
});

test('同じEOFへ到達するコメントでも確定済みの後続命令は隠さない', async () => {
  for (const [field, suffix] of [
    ...['020200', '5002009901200', '000200', '020200\n210200', '020200999200'].map((suffix) => ['6900200', suffix]),
    ['6901200', '020200901200900200 x901200'],
  ] as const) {
    const original = '010200' + field + '200' + suffix;
    const partial = original.slice(0, 2) + original.slice(3);
    const diagnosis = await checkSource(cli, original, new AbortController().signal);
    assert.equal(diagnosis?.code, '3064', original);
    assert.equal(completedSource(partial, 1, '010'), original);
    const result = completedSource(partial, 1, '020');
    assert.equal(result, '020200' + suffix);
    if (suffix.endsWith('999200')) assert.equal((await checkSource(cli, result, new AbortController().signal))?.code, '4000');
    else assert.equal(await checkSource(cli, result, new AbortController().signal), undefined);
    assert(!completionEdits(scan(partial), 1).some((edit) => edit.alternative), partial);
  }
});

// Keep these overlap fixtures lexically intact even though their original byte
// values are now diagnosed by the CLI. Completion must not rewrite user data.
test('文字列内の範囲外の変数IDや未検証ジャンプを後続命令と誤認しない', async () => {
  for (const opcode of ['510', '511', '700', '701', '702']) {
    const original = '0102009' + opcode + '200990256200';
    const partial = original.slice(0, 2) + original.slice(3);
    assert.equal((await checkSource(cli, original, new AbortController().signal))?.code, '3064', original);
    assert.equal(completedSource(partial, 1, '010'), original);
    assert.equal(completedSource(partial, 1, '020'), '020200', partial);
    assert(!completionEdits(scan(partial), 1).some((edit) => edit.alternative), partial);
  }
});

test('有効な変数IDは推定でき、直接の未検証ジャンプは消さない', async () => {
  for (const opcode of ['510', '511']) {
    const partial = '012009' + opcode + '200990255200';
    const result = completedSource(partial, 1, '020');
    assert.equal(result, '020200' + opcode + '200990255200');
    assert.equal(await checkSource(cli, result, new AbortController().signal), undefined);
  }
  for (const opcode of ['700', '701', '702']) {
    const suffix = opcode + '2009906200';
    assert.equal(completedSource('01200' + suffix, 1, '020'), '020200' + suffix);
    assert.equal(await checkSource(cli, '020200' + suffix, new AbortController().signal), undefined);
  }
});

test('PRINT_STRINGの区切りが欠けても完全な引数と後続命令を重複させない', async () => {
  for (const prefix of ['010', '01', '0']) {
    for (const suffix of ['', '020200', '5002009901200', '900200 comment']) {
      const body = '297298200' + suffix;
      const source = prefix + body;
      const result = completedSource(source, prefix.length, '010');
      assert.equal(result, '010200' + body, source);
      assert.equal(await checkSource(cli, result, new AbortController().signal), undefined, result);
    }
  }
});

test('区切り欠落時に文字コードが命令番号と重なる場合も引数の復元を選べる', async () => {
  const results: string[] = [];
  for (let value = 0; value < 256; value++) {
    for (let width = String(value).length; width <= 9; width++) {
      const field = String(width) + String(value).padStart(width, '0');
      if (field === '200') continue;
      for (const suffix of ['', '020200', '5002009901200']) {
        const body = field + '200' + suffix;
        for (const prefix of ['010', '01', '0']) {
          const source = prefix + body;
          const expected = '010200' + body;
          const edits = completionEdits(scan(source), prefix.length).filter((edit) => edit.instruction[0] === '010');
          const restored = edits.find((edit) => source.slice(0, edit.start) + edit.text + source.slice(edit.end) === expected);
          // A truly valid complete opcode takes priority over interpreting its
          // digits as a partial opcode with a missing separator.
          if (!restored && prefix.length < 3 && instructions.some(([opcode]) => source.startsWith(opcode + '200'))) continue;
          assert(restored, source);
          results.push(expected);
        }
      }
    }
  }
  assert(results.length > 16_000);
  assert.equal(await checkSource(cli, results.join('\n'), new AbortController().signal), undefined);
  assert.equal(completedSource('010210200', 3, '010'), '010200210200');
  assert.equal(completedSource('010210200', 3, '010', true), '010200297298200210200');
  assert.equal(completedSource('01210200', 2, '010'), '010200297298200210200');
  assert.equal(completedSource('01210200', 2, '010', true), '010200210200');
  assert.deepEqual(completionEdits(scan('010297298200'), 5), []);
});

test('区切りを欠いた暫定010と1桁prefixの両方の文字列を復元できる', async () => {
  for (const previous of ['', '020200', '901200x901200']) {
    for (const suffix of ['', '020200', '5002009901200']) {
      for (const body of ['297200', '297298200', '210200', '9000000000200']) {
        // 10 is a length-one NUL character, not necessarily part of 010.
        const source = previous + '010' + body + suffix;
        const expected = previous + '01020010' + body + suffix;
        const candidates = completionEdits(scan(source), previous.length + 1)
          .filter((edit) => edit.instruction[0] === '010');
        const recovered = candidates.find((edit) =>
          source.slice(0, edit.start) + edit.text + source.slice(edit.end) === expected);
        assert(recovered, source);
        assert.equal(recovered.end, previous.length + 1);
        assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
        assert(candidates.some((edit) => source.slice(0, edit.start) + edit.text + source.slice(edit.end) ===
          previous + '010200' + body + suffix), source);
      }
    }
  }
  // Both interpretations are valid, but have different actual data.
  const source = '010297200';
  const restored = completionEdits(scan(source), 1).find((edit) => edit.instruction[0] === '010' && edit.end === 1);
  assert(restored);
  const directory = await mkdtemp(join(tmpdir(), 'charless-nul-'));
  try {
    const path = join(directory, 'sample.63');
    await writeFile(path, source.slice(0, restored.start) + restored.text + source.slice(restored.end));
    assert.equal(execFileSync(cli, ['64', path], { encoding: 'utf8' }).trim(), '0000  PRINT_STRING "\\0a"');
  } finally {
    await rm(directory, { recursive: true, force: true });
  }
});

test('区切り欠落の文字列境界を別命令の補完でも共有する', async () => {
  for (const previous of ['', '020200', '901200x901200']) {
    for (const suffix of ['', '020200', '5002009901200', '900200 comment']) {
      for (const prefix of ['0', '01', '010']) {
        const source = previous + prefix + '297298200' + suffix;
        for (const opcode of ['000', '020', '030', '040']) {
          const result = completedSource(source, previous.length + 1, opcode);
          assert.equal(result, previous + opcode + '200' + suffix, source);
          assert.equal(await checkSource(cli, result, new AbortController().signal), undefined, result);
        }
      }
    }
  }
});

test('偶然できた010200が不完全な命令なら確定済みの区切りと誤認しない', async () => {
  for (const suffix of ['', '100200', '900200 x\n020200', '101200']) {
    const source = '010200' + suffix;
    for (const [opcode, expected] of [
      ['010', '01020010200' + suffix],
      ['020', '020200' + suffix],
    ] as const) {
      assert.equal(completedSource(source, 1, opcode), expected, source);
      assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
    }
  }
  // A genuinely valid complete 010 still owns its explicit separator.
  assert.equal(completedSource('010200210200', 1, '010'), '010200210200');
  assert.equal(completedSource('010200210200', 1, '020'), '020200');
});

test('実在する区切りの後ろに未完の文字列がある場合はテンプレートで修復する', async () => {
  for (const source of ['010200297', '01020029729', '010200297298', '010200990', '0102002']) {
    for (const caret of [1, 2, 3]) {
      const result = completedSource(source, caret, '010');
      assert.equal(result, '010200297298200', source);
      assert.equal(await checkSource(cli, result, new AbortController().signal), undefined);
    }
  }
});

test('区切り欠落の直接の後続候補が不正なら完全な文字列を優先する', async () => {
  for (const prefix of ['0', '01']) {
    const body = '802200404200';
    const suffix = '020200';
    const source = prefix + body + suffix;
    assert.equal(completedSource(source, prefix.length, '010'), '010200' + body + suffix);
    assert.equal((await checkSource(cli, '010200' + body + suffix, new AbortController().signal))?.code, '3064');
    const edits = completionEdits(scan(source), prefix.length);
    const raw = edits.find((edit) => edit.instruction[0] === '010' && edit.unverified);
    assert(raw?.alternative);
    assert.equal(raw.end, prefix.length);
    if (prefix === '0') assert.equal(completedSource(source, 1, '020'), '020200' + suffix);
  }
});

test('区切り欠落でも直接のコメント候補に確定した後続命令を隠させない', async () => {
  const body = '9002000000200';
  const suffix = '020200';
  for (const prefix of ['0', '01']) {
    const source = prefix + body + suffix;
    assert.equal(completedSource(source, prefix.length, '010'), '010200' + body + suffix);
    assert.equal((await checkSource(cli, '010200' + body + suffix, new AbortController().signal))?.code, '3064');
    if (prefix === '0') assert.equal(completedSource(source, 1, '020'), '020200' + suffix);
    assert(!completionEdits(scan(source), prefix.length).some((edit) => edit.alternative), source);
  }
});

test('区切りなし未完了文字列を繰り返しても文字アクセスが二次的に増えない', () => {
  function accesses(repetitions: number): number {
    const source = '0103'.repeat(repetitions);
    const original = String.prototype.charAt;
    const startsWith = String.prototype.startsWith;
    let count = 0;
    try {
      String.prototype.charAt = function (position) {
        if (String(this) === source) count++;
        return original.call(this, position);
      };
      String.prototype.startsWith = function (search, position) {
        if (String(this) === source) count++;
        return startsWith.call(this, search, position);
      };
      assert(scan(source).commands.length > 0);
      return count;
    } finally {
      String.prototype.charAt = original;
      String.prototype.startsWith = startsWith;
    }
  }
  const small = accesses(128);
  const large = accesses(1024);
  assert(small > 0);
  assert(large <= small * 12, '8倍の入力で文字アクセスが増加: ' + small + ' → ' + large);
});

test('先頭NULに全バイト・全桁幅を連結した区切り欠落の補完をCLIで検証する', async () => {
  const results: string[] = [];
  for (let value = 0; value < 256; value++) {
    for (let width = String(value).length; width <= 9; width++) {
      const field = String(width) + String(value).padStart(width, '0');
      if (field === '200') continue;
      for (const suffix of ['', '020200', '5002009901200']) {
        const body = '10' + field + '200';
        const expected = '010200' + body + suffix;
        for (const prefix of ['0', '01', '010']) {
          const source = prefix + body + suffix;
          const edits = completionEdits(scan(source), prefix.length);
          let restored = false;
          for (const edit of edits) {
            const expanded = edit.text.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
            const result = source.slice(0, edit.start) + expanded + source.slice(edit.end);
            if (edit.instruction[0] === '010' && result === expected) restored = true;
            if (edit.unverified) {
              assert(edit.alternative, source);
              continue;
            }
            assert(result.endsWith(suffix), source);
            results.push(result);
          }
          assert(restored, source);
        }
      }
    }
  }
  assert(results.length > 40_000);
  assert.equal(await checkSource(cli, results.join('\n'), new AbortController().signal), undefined);
});

test('確定済みの文字列と長いコメントの通常編集は全文先読みを構築しない', () => {
  const source = '010200297200900200' + 'x'.repeat(200_000);
  const startsWith = String.prototype.startsWith;
  const charAt = String.prototype.charAt;
  let count = 0;
  try {
    String.prototype.startsWith = function (search, position) {
      if (String(this) === source) count++;
      return startsWith.call(this, search, position);
    };
    String.prototype.charAt = function (position) {
      if (String(this) === source) count++;
      return charAt.call(this, position);
    };
    const syntax = scan(source);
    assert.equal(syntax.tokens.at(-1)?.type, 'comment');
    for (const caret of [1, 2, 3]) {
      assert.equal(completionEdits(syntax, caret).find((edit) => edit.instruction[0] === '010')?.text, '010');
    }
    assert.deepEqual(completionEdits(syntax, 8), []);
    assert.deepEqual(completionEdits(syntax, source.length), []);
    assert(count < 500, '通常編集で全文先読み: ' + count);
  } finally {
    String.prototype.startsWith = startsWith;
    String.prototype.charAt = charAt;
  }
});

test('後続命令のさらに後に別の構文エラーがあっても無関係な命令を削除しない', () => {
  for (const prefix of ['0200', '01200']) {
    for (const suffix of ['5002009901200', '5102009900200', '5112009900200',
      '010200297298200', '01020040001200']) {
      for (const invalid of ['999200', '500', '?', ' 500']) {
        const source = prefix + suffix + invalid;
        const expected = '020200' + suffix + invalid;
        const primary = completedSource(source, 1, '020');
        if (primary !== expected) {
          // A complete literal can also explain the whole input. Preserve
          // the known successor by a separately labelled, explicit choice.
          assert.equal(completedSource(source, 1, '020', true), expected, source);
          const candidate = completionEdits(scan(source), 1).find((edit) =>
            edit.instruction[0] === '020' && edit.alternative);
          assert(candidate && candidate.end === prefix.length);
        }
      }
    }
  }
});

test('字句上完全な文字列とエラーの残る後続入力の両解釈を明示的に区別する', async () => {
  const source = '012005002009901200999200';
  const literal = '0102005002009901200999200';
  assert.equal((await checkSource(cli, literal, new AbortController().signal))?.code, '3064');
  assert.equal(completedSource(source, 1, '010'), literal);
  assert.equal(completedSource(source, 1, '020'), '020200');
  assert.equal(completedSource(source, 1, '020', true), '0202005002009901200999200');
  assert.equal(completedSource(source, 2, '010', true), '0102002972982005002009901200999200');
});

test('区切りなしHALTの直後に入力したprefixを既存の区切りと誤認しない', async () => {
  for (const [source, caret, expected] of [
    ['0002000200', 4, '000210200000200'],
    ['0002000', 4, '000210200000'],
    ['0202000002000200', 10, '020200000210200000200'],
    ['0000002000200', 7, '000000210200000200'],
  ] as const) {
    assert.equal(completedSource(source, caret, '210'), expected);
    assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
  }
  // A real separator inside a valid HALT is not an insertion point.
  for (const source of ['000200', '000200020200', '000200000200']) {
    assert.deepEqual(completionEdits(scan(source), 4), [], source);
    assert.deepEqual(completionEdits(scan(source), 5), [], source);
  }
});

test('長い未終端文字列で先読みの文字アクセス数が二次的に増加しない', () => {
  // Count real string operations, not wall-clock time (which depends on CI load).
  function accesses(repetitions: number): number {
    const source = '01200' + '6010200'.repeat(repetitions);
    const startsWith = String.prototype.startsWith;
    const charAt = String.prototype.charAt;
    let count = 0;
    try {
      String.prototype.startsWith = function (search, position) {
        if (String(this) === source) count++;
        return startsWith.call(this, search, position);
      };
      String.prototype.charAt = function (position) {
        if (String(this) === source) count++;
        return charAt.call(this, position);
      };
      const syntax = scan(source);
      assert.equal(syntax.source, source);
      assert(syntax.commands.length > 0);
      return count;
    } finally {
      String.prototype.startsWith = startsWith;
      String.prototype.charAt = charAt;
    }
  }
  const small = accesses(128);
  const large = accesses(1024);
  assert(small > 0);
  assert(large <= small * 12, `8倍の入力で文字アクセスが ${(large / small).toFixed(1)} 倍: ${small} → ${large}`);
});

test('全256バイト値と長さ1〜9の有効な文字コード表現を補完で維持する', async () => {
  const originals: string[] = [];
  for (let value = 0; value < 256; value++) {
    const digits = String(value);
    for (let width = digits.length; width <= 9; width++) {
      const field = String(width) + digits.padStart(width, '0');
      if (field === '200') continue; // Reserved terminator, not a character.
      const original = '010200' + field + '200';
      originals.push(original);
      for (const length of [1, 2]) assert.equal(completedSource(original.slice(0, length) + original.slice(3), length, '010'), original);
    }
  }
  // Validate the entire generated corpus using the native tokenizer.
  assert.equal(await checkSource(cli, originals.join('\n'), new AbortController().signal), undefined);
});

test('全バイト表現と全後続命令で復元・変換・代替補完がCLIの構文検査を通る', async () => {
  const expand = (snippet: string) => snippet.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
  const successors = ['', '000', ...instructions.map((instruction) => expand(instructionSnippet(instruction)))];
  const results: string[] = [];
  for (let value = 0; value < 256; value++) {
    const digits = String(value);
    for (let width = digits.length; width <= 9; width++) {
      const field = String(width) + digits.padStart(width, '0');
      if (field === '200') continue;
      for (const suffix of successors) {
        const original = '010200' + field + '200' + suffix;
        for (const length of [1, 2]) {
          const partial = original.slice(0, length) + original.slice(3);
          // At the first digit PRINT and PRINT_STRING are both candidates.
          for (const edit of completionEdits(scan(partial), 1)) {
            const opcode = edit.instruction[0];
            if (opcode !== '010' && opcode !== '020') continue;
            const result = partial.slice(0, edit.start) + expand(edit.text) + partial.slice(edit.end);
            if (opcode === '010' && !edit.alternative) assert.equal(result, original);
            if (edit.unverified) {
              // These choices intentionally retain a pre-existing malformed
              // suffix rather than claiming to be syntax-valid.
              assert(edit.alternative);
              assert.equal(edit.end, length + 3);
              assert.equal(result, expand(instructionSnippet(edit.instruction)) + partial.slice(length + 3));
            } else {
              results.push(result);
            }
          }
        }
      }
    }
  }
  // A single invocation tests all edits independently of the tolerant scanner.
  // All jump fixtures target byte 0, a real instruction boundary in this batch.
  assert(results.length > 250_000);
  const diagnosis = await checkSource(cli, results.join('\n'), new AbortController().signal);
  assert.equal(diagnosis, undefined, diagnosis?.raw);
});

test('既存命令の直前の1桁・2桁の補完は既存命令を1文字も変更しない', async () => {
  for (const successor of ['210200', '020200', '000200', '000', '5002009901200', '0102003210200']) {
    for (const [prefix, opcode, text] of [
      ['5', '500', '5002009901200'], ['50', '500', '5002009901200'],
      ['2', '210', '210200'], ['21', '210', '210200'],
    ] as const) {
      const source = prefix + successor;
      const expected = text + successor;
      assert.equal(completedSource(source, prefix.length, opcode), expected, source);
      assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined, expected);
    }
  }
});

test('全命令の1桁・2桁入力と全後続命令の組み合わせで後続を保持する', () => {
  const expand = (snippet: string) => snippet.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
  const successors = [...instructions.map((instruction) => expand(instructionSnippet(instruction))),
    '000', '900200 comment', '901200x901200', '01020040001200'];
  for (const previous of ['', '020200', '000', '901200x901200']) {
    for (const instruction of instructions) {
      for (const length of [1, 2]) {
        const opcode = instruction[0];
        const prefix = previous + opcode.slice(0, length);
        for (const suffix of successors) {
          const source = prefix + suffix;
          assert.equal(completedSource(source, prefix.length, opcode),
            previous + expand(instructionSnippet(instruction)) + suffix, source + ' / ' + opcode);
        }
      }
    }
  }
});

test('曖昧な部分文字列命令では元の引数を優先し、別の補完で後続命令を保持する', async () => {
  for (const [source, original, inserted] of [
    ['01200210200', '010200210200', '010200297298200210200'],
    ['012003210200', '0102003210200', '010200297298200210200'],
    ['01200297210200', '010200297210200', '010200297298200210200'],
  ] as const) {
    assert.equal(completedSource(source, 2, '010'), original);
    assert.equal(completedSource(source, 2, '010', true), inserted);
    for (const text of [original, inserted]) assert.equal(await checkSource(cli, text, new AbortController().signal), undefined);
  }
  assert.equal(completionEdits(scan('0120040001200'), 2).filter((edit) => edit.instruction[0] === '010').length, 1);
  // A caret inside an already-valid HALT must not be interpreted as a new
  // prefix overlapping the next HALT.
  for (const caret of [1, 2]) {
    assert.equal(completedSource('000000200', caret, '000'), '000200000200');
  }
  for (const [source, offset] of [
    ['0102005210200200', 7], ['5002009905210200', 10], ['900200 5210200', 8], ['PUSH5210200', 5],
    ['5002009901200', 4], ['5002009901200', 7],
  ] as const) assert.deepEqual(completionEdits(scan(source), offset), [], source);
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
  assert(diagnosis);
  assert.deepEqual(diagnosis, {
    raw: '4000999' + (Buffer.byteLength(prefix) + 1),
    code: '4000', opcode: '999', position: Buffer.byteLength(prefix) + 1, message: messages['4000'],
  });
  assert.deepEqual(diagnosticOffsets(source, diagnosis), { start: prefix.length, end: prefix.length + 3 });
  const incomplete = prefix + '500';
  const eof = await checkSource(cli, incomplete, signal);
  assert(eof);
  assert.deepEqual(diagnosticOffsets(incomplete, eof), { start: incomplete.length, end: incomplete.length });
  for (const raw of ['30010001\r\n', '30010002']) {
    const parsed = parseDiagnostic(raw);
    assert(parsed);
    assert.deepEqual(diagnosticOffsets('🐈', parsed), { start: 0, end: 2 });
  }
  for (const raw of ['20010000', '30010009999']) {
    const parsed = parseDiagnostic(raw);
    assert(parsed);
    assert.equal(diagnosticOffsets(source, parsed), undefined);
  }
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

test('CLI の引数・環境のエラーはソース診断に含めない', () => {
  for (const raw of ['10020000', '10050000']) {
    assert.throws(() => checkFailure(raw + '\n'), new RegExp(raw + '.*v1\\.1\\.0'));
  }
  for (const raw of ['20010000', '20040001', '80010000', '80010001', '40009990']) {
    assert.throws(() => checkFailure(raw + '\n'), new RegExp(raw));
  }
  for (const raw of ['30010001', '40009991', '47007001', '525651110']) {
    assert.equal(checkFailure(raw + '\n')?.raw, raw);
  }
});

test('CLI の設定が空欄の場合だけ PATH を使う', () => {
  assert.equal(cliExecutable('  \t '), process.platform === 'win32' ? '63.exe' : '63');
  assert.equal(cliExecutable(' ' + cli + ' '), cli);
  for (const invalid of ['.', '..', 'C:63.exe', '63', '63.exe', './63', 'bin/63']) {
    assert.throws(() => cliExecutable(invalid), /絶対パス/);
  }
  for (const invalid of [null, 63, { path: cli }]) {
    assert.throws(() => cliExecutable(invalid), /絶対パス/);
  }
});

test('一時ファイルを削除できなくても検査結果や失敗の理由を保持する', async (t) => {
  const leftovers: PathLike[] = [];
  const cleanup = t.mock.method(fs, 'rm', async (directory: PathLike) => {
    leftovers.push(directory);
    throw Object.assign(new Error('locked'), { code: 'EBUSY' });
  });
  const signal = new AbortController().signal;
  try {
    assert.equal(await checkSource(cli, '020200', signal), undefined);
    assert.equal((await checkSource(cli, '999200', signal))?.raw, '40009991');
    await assert.rejects(checkSource(join(root, 'does-not-exist', '63'), '999', signal), /CLI が見つかりません/);
    assert.equal(leftovers.length, 3);
  } finally {
    cleanup.mock.restore();
    await Promise.all(leftovers.map((directory) => rm(directory, { recursive: true, force: true })));
  }
});

test('PUSH から変数命令への補完で範囲外の値は明示的に選択して修正できる', async () => {
  for (const [value, valid] of [['0', true], ['255', true], ['256', false],
    ['0'.repeat(62) + '1', true], ['0'.repeat(63) + '1', false], ['9'.repeat(100), false]] as const) {
    for (const [prefix, separator] of [['500', '200'], ['5', '200'], ['5', '']] as const) {
      const source = prefix + separator + '990' + value + '200020200';
      for (const opcode of ['510', '511']) {
        const edit = completionEdits(scan(source), 1).find((e) => e.instruction[0] === opcode);
        assert(edit, source);
        if (valid) {
          assert.equal(edit.snippet, false, source);
          assert.equal(edit.text, opcode + (separator ? '' : '200'));
          assert.equal(await checkSource(cli, source.slice(0, edit.start) + edit.text + source.slice(edit.end),
            new AbortController().signal), undefined);
        } else {
          assert.equal(edit.snippet, true, source);
          assert.equal(edit.requiresOperandEdit, true);
          assert.equal(edit.text, opcode + '200990${1:' + value + '}200$0');
          assert.equal(source.slice(edit.end), '020200');
          const corrected = source.slice(0, edit.start) + edit.text.replace(/\$\{1:[0-9]+\}/, '255').replace('$0', '') +
            source.slice(edit.end);
          assert.equal(await checkSource(cli, corrected, new AbortController().signal), undefined);
        }
      }
    }
  }
});

test('連続する区切りなしHALTの直前に入力したprefixは完全な後続命令列を維持する', async () => {
  for (const previous of ['', '020200', '000200']) {
    for (const suffix of ['000000', '000000200', '000040200', '000010200297200']) {
      for (const [prefix, opcode] of [['0', '020'], ['00', '000']] as const) {
        const source = previous + prefix + suffix;
        const caret = previous.length + prefix.length;
        const expected = previous + opcode + '200' + suffix;
        assert.equal(completedSource(source, caret, opcode), expected, source);
        assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
      }
    }
  }
  // Do not reinterpret an established, valid HALT sequence as an insertion.
  assert.equal(completedSource('000000200', 1, '000'), '000200000200');
});

test('局所的に完全な命令と欠落した文字列区切りが重なる場合も妥当な復元を選択できる', async () => {
  for (const [body, suffix] of [['10200', '8052007012009900200'],
    ['40200297200', ''], ['10200', '6002000102004016030989000000120200']] as const) {
    const source = '0' + body + suffix;
    // The greedy first command is complete, but the remainder is malformed.
    assert(await checkSource(cli, source, new AbortController().signal), source);
    for (const opcode of ['010', '020']) {
      const expected = opcode + '200' + (opcode === '010' ? body : '') + suffix;
      const candidates = completionEdits(scan(source), 1).filter((edit) => edit.instruction[0] === opcode);
      assert(candidates.some((edit) => !edit.alternative &&
        source.slice(0, edit.start) + edit.text + source.slice(edit.end) === expected), source + ' / ' + opcode);
      assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
    }
  }
  // A fully valid source must still prioritize the existing real separator.
  assert.equal(completedSource('010200210200', 1, '010'), '010200210200');
});

test('固定seedの複数命令・複数文字フィールドで補完の境界を再検証する', async () => {
  let state = 123456789;
  const random = (bound: number): number => {
    state ^= state << 13;
    state ^= state >>> 17;
    state ^= state << 5;
    return (state >>> 0) % bound;
  };
  const argument = (): string => {
    let value = '';
    const fields = 1 + random(8);
    for (let i = 0; i < fields; i++) {
      const width = 1 + random(9);
      const digits = String(random(Math.min(10 ** width, 256))).padStart(width, '0');
      // 200 is reserved at a field boundary.
      value += width === 2 && digits === '00' ? '201' : String(width) + digits;
    }
    return value + '200';
  };
  const command = (): string => {
    const [opcode, , , kind] = instructions[random(instructions.length)]!;
    if (opcode === '000') return random(2) ? '000' : '000200';
    if (kind === 'string') return opcode + '200' + argument();
    if (kind === 'number') return opcode + '200990' + (opcode.startsWith('7') ? '0' : random(200)) + '200';
    return opcode + '200';
  };
  const expand = (snippet: string) => snippet.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
  const results: string[] = [];
  let insertionChecks = 0, recoveryChecks = 0;
  function verify(source: string, caret: number, opcode: string, expected: string): void {
    const syntax = scan(source);
    // Ambiguity in an already valid command stream is intentionally resolved
    // in favor of that stream, rather than guessing the editing history.
    assert.equal(syntax.strict, syntax.lookahead.terminal(0) === source.length, source);
    if (syntax.strict) return;
    const edits = completionEdits(syntax, caret).filter((edit) => edit.instruction[0] === opcode);
    assert(edits.some((edit) => source.slice(0, edit.start) + expand(edit.text) + source.slice(edit.end) === expected),
      source + ' / ' + opcode);
    results.push(expected);
    if (opcode === '010') recoveryChecks++;
    else insertionChecks++;
  }
  for (let i = 0; i < 12000; i++) {
    const previous = random(2) ? command() : '';
    const suffix = command() + command();
    const instruction = instructions[random(instructions.length)]!;
    const opcode = instruction[0];
    const prefix = opcode.slice(0, 1 + random(2));
    verify(previous + prefix + suffix, previous.length + prefix.length, opcode,
      previous + expand(instructionSnippet(instruction)) + suffix);
    const body = argument(), stringPrefix = random(2) ? '0' : '01';
    verify(previous + stringPrefix + body + suffix, previous.length + stringPrefix.length, '010',
      previous + '010200' + body + suffix);
  }
  assert(insertionChecks > 9000 && recoveryChecks > 9000, 'Insufficient malformed-source coverage');
  assert.equal(await checkSource(cli, results.join('\n'), new AbortController().signal), undefined);
});

test('数値引数の末尾区切り欠落でも後続命令・コメントを維持する', async () => {
  for (const prefix of ['5', '50', '500']) {
    for (const separator of ['', '200']) {
      for (const suffix of ['51020099023200', '511200990255200020200',
        '900200 memo\n020200', '901200memo901200020200', ' 020200']) {
        const source = prefix + separator + '9901' + suffix;
        for (const opcode of ['500', '501', '510', '511', '520']) {
          if (!opcode.startsWith(prefix)) continue;
          const expected = opcode + (['500', '510', '511'].includes(opcode) ? '2009901200' : '200') + suffix;
          const actual = completedSource(source, prefix.length, opcode);
          assert.equal(actual, expected, source + ' / ' + opcode);
          assert.equal(await checkSource(cli, actual, new AbortController().signal), undefined);
        }
      }
    }
  }
  assert.equal(completedSource('5002009901510200', 2, '500'), '5002009901510200');
});

test('局所的な文字列の解釈が後続を壊す場合は全体が成立する補完を最優先する', async () => {
  const source = '0102008052007012009900200';
  for (const [opcode, expected] of [
    ['010', '010200102008052007012009900200'],
    ['020', '0202008052007012009900200'],
    ['040', '0402008052007012009900200'],
  ] as const) {
    const actual = completedSource(source, 1, opcode);
    assert.equal(actual, expected);
    assert.equal(await checkSource(cli, actual, new AbortController().signal), undefined);
  }
});

test('数値末尾の2・20と後続の0が区切りに重なっても復元する', async () => {
  for (const [value, suffix] of [['2', '000520200'], ['20', '030200900200 memo'],
    ['73157932', '000602200210200'], ['96519020', '020200901200memo901200501200']] as const) {
    const source = '50200990' + value + suffix;
    const expected = '500200990' + value + '200' + suffix;
    assert.equal(completedSource(source, 2, '500'), expected);
    assert.equal(completedSource(source, 2, '501'), '501200' + suffix);
    assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
  }
});

test('終端のない数値と裸HALTの両解釈を保存し、変換は後続保持を優先する', async () => {
  const source = '509901000 \n020200';
  assert.equal(completedSource(source, 2, '500'), '5002009901000200 \n020200');
  assert.equal(completedSource(source, 2, '500', true), '5002009901200000 \n020200');
  assert.equal(completedSource(source, 2, '501'), '501200000 \n020200');
  // A partial opcode followed by a lexically complete but ambiguous number
  // also permits a successor-preserving alternative, not an implicit guess.
  const ambiguous = '502009901020200';
  assert.equal(completedSource(ambiguous, 2, '500'), '5002009901020200');
  assert.equal(completedSource(ambiguous, 2, '500', true), '5002009901200020200');
  assert.equal(completedSource(ambiguous, 2, '501'), '501200020200');
});

test('曖昧な数値の復元と後続命令を保持する補完は識別可能な候補として返す', () => {
  const source = '509901000 \n020200';
  const edits = completionEdits(scan(source), 2);
  const number = edits.filter((edit) => edit.instruction[0] === '500');
  const conversion = edits.filter((edit) => edit.instruction[0] === '501');
  assert.equal(number.length, 2);
  assert.equal(conversion.length, 2);
  assert.equal('preservesSuccessor' in number[0]! && number[0]!.preservesSuccessor, false);
  assert.equal('preservesSuccessor' in number[1]! && number[1]!.preservesSuccessor, true);
  assert.equal('preservesSuccessor' in conversion[0]! && conversion[0]!.preservesSuccessor, true);
  assert.equal('preservesSuccessor' in conversion[1]! && conversion[1]!.preservesSuccessor, false);
});

test('固定seedの数値区切り欠落と後続命令をネイティブCLIで検証する', async () => {
  let state = 0x63200199;
  const random = (bound: number): number => {
    state ^= state << 13;
    state ^= state >>> 17;
    state ^= state << 5;
    return (state >>> 0) % bound;
  };
  const number = (): string => String(random(100000000)).replace(/200/g, '201');
  const literal = (): string => {
    let value = '';
    for (let i = 1 + random(4); i > 0; i--) {
      const width = 1 + random(9);
      const digits = String(random(Math.min(10 ** width, 256))).padStart(width, '0');
      value += width === 2 && digits === '00' ? '201' : String(width) + digits;
    }
    return value + '200';
  };
  // Jump operands depend on the final byte positions; deliberately exclude
  // them from the concatenated corpus, which is checked as one program.
  const opcodes = instructions.filter(([opcode]) => !opcode.startsWith('7'));
  const fragment = (): string => {
    switch (random(8)) {
      case 0: return '900200 あ🐈 010200 000 \r\n';
      case 1: return '901200 コメント 900200 000\n010200901200';
      case 2: return ' \r\n\t';
    }
    const [opcode, , , kind] = opcodes[random(opcodes.length)]!;
    if (opcode === '000') return random(2) ? '000' : '000200';
    if (kind === 'string') return opcode + '200' + literal();
    if (kind === 'number') return opcode + '200990' + (opcode === '500' ? number() : random(200)) + '200';
    return opcode + '200';
  };
  const results: string[] = [];
  let checked = 0;
  for (let i = 0; i < 12000; i++) {
    const previous = random(2) ? fragment() + fragment() : '';
    const suffix = fragment() + fragment() + fragment();
    const value = number();
    const prefix = ['5', '50', '500'][random(3)]!;
    const separator = random(2) ? '200' : '';
    const source = previous + prefix + separator + '990' + value + suffix;
    const expected = previous + '500200990' + value + '200' + suffix;
    const syntax = scan(source);
    if (!scan(expected).strict || syntax.strict) continue;
    const command = syntax.commands.find((candidate) => candidate.start === previous.length);
    if (command?.complete && syntax.lookahead.terminal(command.end) === source.length) continue;
    const candidates = completionEdits(syntax, previous.length + prefix.length)
      .filter((edit) => edit.instruction[0] === '500')
      .map((edit) => source.slice(0, edit.start) + edit.text.replace(/\$\{1:(\d+)\}/g, '$1')
        .replace(/\$0/g, '') + source.slice(edit.end));
    const preserving = candidates.find((candidate) => candidate.endsWith(suffix) && scan(candidate).strict);
    assert(preserving, source);
    assert(candidates[0] && scan(candidates[0]).strict, source);
    results.push(candidates[0], preserving);
    checked++;
  }
  assert(checked > 5000, 'Insufficient malformed numeric coverage');
  assert.equal(await checkSource(cli, results.join('\n'), new AbortController().signal), undefined);
});

test('範囲外文字コードを含む代替命令列で確定済みの引数境界を狭めない', async () => {
  const partial = '0120060102003999200020200';
  const restored = completedSource(partial, 1, '010');
  assert.equal(restored, '01020060102003999200020200');
  assert.equal((await checkSource(cli, restored, new AbortController().signal))?.code, '3064');
  const converted = completedSource(partial, 1, '020');
  assert.equal(converted, '020200020200');
  assert.equal(await checkSource(cli, converted, new AbortController().signal), undefined);
});

test('裸のHALTの直後で区切りと重なる命令の接頭辞を補完する', async () => {
  const completed = completedSource('0002000000', 4, '210');
  assert.equal(completed, '000210200000000');
  assert.equal(await checkSource(cli, completed, new AbortController().signal), undefined);
  assert.equal(completionRange(scan('000200000'), 4), undefined, 'A valid HALT separator is not a prefix');
});

test('範囲外の文字列候補が独立した命令とコメントの境界を横切る場合は後続入力を保持する', async () => {
  const suffix = '804200901200 900200 x 000901200';
  for (const [prefix, opcode, expected] of [
    ['0', '020', '020200' + suffix],
    ['0', '010', '010200297298200' + suffix],
    ['01', '010', '010200297298200' + suffix],
  ] as const) {
    const source = prefix + suffix;
    assert.equal(completedSource(source, prefix.length, opcode), expected);
    assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
  }
});

test('区切り欠落の空文字列はテンプレートとは別の補完として復元できる', async () => {
  for (const prefix of ['0', '01']) {
    for (const suffix of ['', '020200', '900200 コメント\n020200', '804200901200 900200 x 000901200']) {
      const source = prefix + '200' + suffix;
      const expected = '010200200' + suffix;
      const edits = completionEdits(scan(source), prefix.length);
      assert(edits.some((edit) => edit.instruction[0] === '010' && edit.alternative && !edit.snippet &&
        source.slice(0, edit.start) + edit.text + source.slice(edit.end) === expected), source);
      assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
    }
  }
});

test('区切りのある部分文字列でも無効な推定引数は後続命令とコメントを隠さない', async () => {
  const suffix = '804200901200 900200 x 000901200';
  const source = '0200' + suffix;
  const converted = completedSource(source, 1, '020');
  assert.equal(converted, '020200' + suffix);
  assert.equal(await checkSource(cli, converted, new AbortController().signal), undefined);
});

test('補完後の命令境界でジャンプ先を検証し、範囲外の文字列候補に後続命令を消させない', async () => {
  for (const [previous, address] of [
    ['', '0'], ['', '6'], ['', '24'], ['', '38'],
    ['900200 あ🐈\n', '15'], ['900200 あ🐈\n', '21'], ['900200 あ🐈\n', '39'],
    ['020200', '6'], ['020200', '12'],
  ] as const) {
    const suffix = '803200901200901200700200990' + address + '200';
    const source = previous + '0' + suffix;
    const expected = previous + '020200' + suffix;
    const converted = completedSource(source, previous.length + 1, '020');
    assert.equal(converted, expected, source);
    assert.equal(await checkSource(cli, converted, new AbortController().signal), undefined, source);
  }
});

test('ジャンプ先が補完候補の実際の長さと一致する場合にだけ後続命令を検証済みとする', async () => {
  const suffix = '8032009012009012007002009906200';
  const source = '0' + suffix;
  const edits = completionEdits(scan(source), 1);
  assert(edits.some((edit) => edit.instruction[0] === '020' && edit.end === 1 && !edit.unverified));
  const template = edits.find((edit) => edit.instruction[0] === '010' && edit.end === 1 && edit.snippet && !edit.unverified);
  assert.equal(template, undefined, 'The longer string template would move the target inside its argument');
  assert.equal((await checkSource(cli, '010200297298200' + suffix, new AbortController().signal))?.code, '4700');

  const emptySuffix = '8032009012009012007002009909200';
  const emptySource = '0200' + emptySuffix;
  const emptyEdit = completionEdits(scan(emptySource), 1).find((edit) =>
    edit.instruction[0] === '010' && !edit.snippet && emptySource.slice(0, edit.start) +
      edit.text + emptySource.slice(edit.end) === '010200200' + emptySuffix);
  assert(emptyEdit, 'The empty string is shorter than the default string template');
  assert.equal(await checkSource(cli, '010200200' + emptySuffix, new AbortController().signal), undefined);
});

test('空文字列の区切りを補う場合もジャンプ先を復元後の実際の位置で検証する', async () => {
  for (const suffix of ['0202007002009909200', '2102007002009909200']) {
    const source = '0200' + suffix;
    const edits = completionEdits(scan(source), 1);
    const restored = edits.find((edit) => edit.instruction[0] === '010' && edit.alternative && !edit.snippet &&
      source.slice(0, edit.start) + edit.text + source.slice(edit.end) === '010200200' + suffix);
    assert(restored, source);
    assert.equal(await checkSource(cli, '010200200' + suffix, new AbortController().signal), undefined);
  }
  // A target inside the restored literal is not independently safe.
  const invalid = '02000202007002009907200';
  const edits = completionEdits(scan(invalid), 1);
  assert(!edits.some((edit) => edit.instruction[0] === '010' && edit.alternative && !edit.snippet && !edit.unverified));
  assert(edits.some((edit) => edit.instruction[0] === '010' && edit.alternative && !edit.snippet && edit.unverified));
});

test('文字コードのためジャンプ先を検証できない場合は後続を保持する未検証の候補を返す', async () => {
  const suffix = '8032009012009012007002009900200';
  for (const encoding of ['shiftjis', 'windows1252']) {
    const source = '0' + suffix;
    const edits = completionEdits(scan(source), 1, encoding).filter((edit) => edit.instruction[0] === '020');
    const conservative = edits.find((edit) => !edit.alternative);
    assert(conservative?.replacesInferredOperand, encoding + ': inferred operand replacement must be identified');
    const preserving = edits.find((edit) => edit.end === 1 && edit.alternative && edit.unverified && edit.preservesSuccessor);
    assert(preserving, encoding + ': an unverified but non-destructive alternative is required');
    const restored = source.slice(0, preserving.start) + preserving.text + source.slice(preserving.end);
    assert.equal(restored, '020200' + suffix);
    assert.equal(await checkSource(cli, restored, new AbortController().signal), undefined);
  }
});

test('前方の無関係な構文エラーがあっても後続入力を保持する未検証の候補を返す', async () => {
  const previous = '999200\n';
  const suffix = '8032009012009012007002009907200';
  const source = previous + '0' + suffix;
  const edits = completionEdits(scan(source), previous.length + 1).filter((edit) => edit.instruction[0] === '020');
  const conservative = edits.find((edit) => !edit.alternative);
  assert(conservative?.replacesInferredOperand);
  const preserving = edits.find((edit) => edit.end === previous.length + 1 && edit.alternative && edit.unverified && edit.preservesSuccessor);
  assert(preserving);
  const restored = source.slice(0, preserving.start) + preserving.text + source.slice(preserving.end);
  assert.equal(restored, previous + '020200' + suffix);
  assert.equal((await checkSource(cli, restored, new AbortController().signal))?.raw, '40009991');
});

test('空文字列の代替候補はジャンプ先を検証できない場合も保持して未検証と明示する', () => {
  const suffix = '2102007002009909200';
  const source = '0200' + suffix;
  const edits = completionEdits(scan(source), 1, 'shiftjis');
  const preserving = edits.find((edit) => edit.instruction[0] === '010' && edit.alternative && edit.unverified &&
    !edit.snippet && edit.preservesSuccessor && source.slice(0, edit.start) + edit.text + source.slice(edit.end) === '010200200' + suffix);
  assert(preserving);
});

test('範囲外の文字列候補が後続命令を横切り、その後に別のエラーがあっても保持する選択肢を失わない', async () => {
  for (const [suffix, validOpcode] of [
    ['8032009012009012007002009906200', '020'],
    ['804200901200 900200 x 000901200', '020'],
    ['80320090120090120070020099015200', '010'],
  ] as const) {
    for (const prefix of ['0', '0200', '01', '01200']) {
      if (prefix.startsWith('01') && validOpcode !== '010') continue;
      const offset = prefix.startsWith('01') ? 2 : 1;
      const template = instructionSnippet(instructions.find(([opcode]) => opcode === validOpcode)!).replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
      const expected = template + suffix;
      assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined, expected);
      for (const trailing of ['\n999200', '\n500', '\n?']) {
        const source = prefix + suffix + trailing;
        for (const encoding of ['utf8', 'utf8bom', 'shiftjis']) {
          const edits = completionEdits(scan(source), offset, encoding).filter((edit) => edit.instruction[0] === validOpcode);
          const preserving = edits.find((edit) => edit.end === prefix.length && edit.snippet &&
            edit.unverified && edit.preservesSuccessor);
          assert(preserving?.alternative, source + ' / ' + encoding);
          assert.equal(source.slice(0, preserving.start) + template + source.slice(preserving.end), expected + trailing);
          for (const destructive of edits.filter((edit) => edit.end > prefix.length)) {
            assert(destructive.replacesInferredOperand && !destructive.preservesSuccessor, source + ' / ' + encoding);
          }
        }
        const diagnosis = await checkSource(cli, expected + trailing, new AbortController().signal);
        assert(diagnosis && diagnosis.position > expected.length, diagnosis?.raw);
      }
    }
  }
});

test('後続の構文が完結しない場合、空文字列を保持する候補も検証済みとしない', () => {
  for (const suffix of ['8032009012009012007002009909200', '2102007002009909200', '5002009901200']) {
    const source = '0200' + suffix + '\n999200';
    const candidate = completionEdits(scan(source), 1).find((edit) =>
      edit.instruction[0] === '010' && !edit.snippet && source.slice(0, edit.start) +
      edit.text + source.slice(edit.end) === '010200200' + suffix + '\n999200');
    assert(candidate?.unverified && candidate.preservesSuccessor, source);
  }
});

test('局所的に一致する文字列の終端でも後続全体が未完なら保持候補を検証済みとしない', () => {
  for (const prefix of ['0', '01', '0200', '01200']) {
    for (const suffix of ['2102007002009909200', '210200', '5002009901200999200']) {
      const source = prefix + suffix + '\n999200';
      const offset = prefix.startsWith('01') ? 2 : 1;
      for (const opcode of offset === 2 ? ['010'] : ['010', '020']) {
        const candidate = completionEdits(scan(source), offset).find((edit) =>
          edit.instruction[0] === opcode && edit.snippet && edit.end === prefix.length);
        assert(candidate?.unverified && candidate.preservesSuccessor, source + ' / ' + opcode);
      }
    }
  }
});

test('裸HALTが重なる接頭辞の補完は後方の別エラーでも正常な後続の桁を消さない', async () => {
  for (const [previous, prefix, suffix, opcode] of [
    ['', '0', '000000210200', '020'],
    ['', '0', '000000200600200', '040'],
    ['000', '2', '000000', '210'],
    ['000', '2', '000200', '210'],
  ] as const) {
    const trailing = '\n999200';
    const source = previous + prefix + suffix + trailing;
    const expected = previous + opcode + '200' + suffix + trailing;
    const preserving = completedSource(source, previous.length + prefix.length, opcode);
    assert.equal(preserving, expected, source);
    const diagnosis = await checkSource(cli, preserving, new AbortController().signal);
    assert.equal(diagnosis?.raw, '4000999' + (expected.length - trailing.length + 2));
  }
  // A greedy valid HALT separator still owns its digits when both parses
  // reach the same later error.
  assert.deepEqual(completionEdits(scan('000200000\n999200'), 4), []);
});

test('数値の終端と後続命令が重なる場合、別の構文エラーでも保持する候補を失わない', async () => {
  for (const [stem, caret, value, suffix] of [
    ['502009901', 2, '1', '600200'],
    ['509901', 2, '1', '805200'],
    ['59900', 1, '0', '000'],
    ['5200990', 1, '1', '800200'], // Missing value: use the template default.
  ] as const) {
    for (const previous of ['', '020200\n']) {
      for (const trailing of ['\n999200', '\n500', '\n?']) {
        const source = previous + stem + suffix + trailing;
        const boundary = previous.length + stem.length;
        const candidates = completionEdits(scan(source), previous.length + caret);
        for (const opcode of ['500', '501']) {
          const edits = candidates.filter((edit) => edit.instruction[0] === opcode);
          const preserving = edits.find((edit) => edit.end === boundary && edit.preservesSuccessor);
          assert(preserving?.unverified, source + ' / ' + opcode);
          const replacement = preserving.text.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '');
          const expected = previous + opcode + '200' + (opcode === '500' ? '990' + value + '200' : '') + suffix;
          assert.equal(source.slice(0, preserving.start) + replacement + source.slice(preserving.end),
            expected + trailing, source);
          assert.equal(await checkSource(cli, expected, new AbortController().signal), undefined);
          const diagnosis = await checkSource(cli, expected + trailing, new AbortController().signal);
          assert(diagnosis && diagnosis.position > expected.length, diagnosis?.raw);
          if (opcode === '501') {
            assert.equal(edits[0], preserving, 'Prefer preserving the successor when removing the operand');
            assert(edits.some((edit) => edit.end > boundary && edit.replacesInferredOperand && !edit.preservesSuccessor),
              'Separately identify the destructive interpretation');
          }
        }
      }
    }
  }
  // A recognized command with both real separators is still authoritative;
  // another line's error is not evidence that its number was meant as code.
  for (const trailing of ['', '\n999200', '\n?', '020200\n999200', '901200x901200\n999200']) {
    const source = '5002009901600200' + trailing;
    const candidates = completionEdits(scan(source), 2);
    const push = candidates.filter((edit) => edit.instruction[0] === '500');
    const pop = candidates.filter((edit) => edit.instruction[0] === '501');
    assert.equal(push.length, 1, source);
    assert.equal(pop.length, 1, source);
    assert.equal(push[0]?.end, 3);
    assert.equal(pop[0]?.end, 16);
    assert(!pop[0]?.preservesSuccessor, source);
  }
});
