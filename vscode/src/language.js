'use strict';

// Names match the CLI listing. The final field identifies an inline operand.
const instructions = [
  ['000', 'HALT', '実行を終了する'],
  ['010', 'PRINT_STRING', '桁数付き文字コードの列を出力する', 'string'],
  ['020', 'PRINT', 'スタックの先頭を十進数で出力し、改行する'],
  ['030', 'PRINT_HEAP_STRING', 'ヒープ上の終端 0 付き文字列を出力し、改行する'],
  ['040', 'PRINT_CHAR', 'スタックの先頭を1バイトの文字として出力する'],
  ['100', 'READ_CHAR', '桁数付き文字コードを1つ読み、スタックに積む'],
  ['101', 'READ_INT', '符号付き十進数を読み、スタックに積む'],
  ['102', 'READ_STRING', '桁数付き文字コードの列を読み、ヒープの先頭アドレスを積む'],
  ['210', 'NEWLINE', '改行を出力する'],
  ['500', 'PUSH', '指定した非負整数をスタックに積む', 'number'],
  ['501', 'POP', 'スタックの先頭を取り除く'],
  ['510', 'STORE', 'スタックの先頭を変数 ID 0〜255 に保存する', 'number'],
  ['511', 'LOAD', '変数 ID 0〜255 の値をスタックに積む', 'number'],
  ['520', 'MALLOC', '要素数を取り出してヒープを確保し、先頭アドレスを積む'],
  ['521', 'FREE', 'スタックから先頭アドレスを取り出し、対応するヒープ領域を解放する'],
  ['522', 'REALLOC', 'ヒープ領域の要素数を変更し、新しい先頭アドレスを積む'],
  ['523', 'STORE_INDIRECT', 'ヒープ上の指定アドレスに値を保存する'],
  ['524', 'LOAD_INDIRECT', 'ヒープ上の指定アドレスの値をスタックに積む'],
  ['600', 'ADD', 'スタックの2値を加算する'],
  ['601', 'SUB', 'スタックの2値を減算する'],
  ['602', 'MUL', 'スタックの2値を乗算する'],
  ['603', 'DIV', 'スタックの2値を除算し、0 に向けて切り捨てる'],
  ['604', 'MOD', 'スタックの2値の剰余を求める'],
  ['700', 'JUMP', '指定した0始まりのバイト位置へジャンプする', 'number'],
  ['701', 'JZ', '取り出した値が 0 なら指定したバイト位置へジャンプする', 'number'],
  ['702', 'JNZ', '取り出した値が 0 以外なら指定したバイト位置へジャンプする', 'number'],
  ['800', 'EQS', 'ヒープ上の2つの文字列が等しければ 1 を積む'],
  ['801', 'EQN', '2つの数値が異なれば 1 を積む'],
  ['802', 'GT', '下の値が上の値より大きければ 1 を積む'],
  ['803', 'LT', '下の値が上の値より小さければ 1 を積む'],
  ['804', 'GTE', '下の値が上の値以上なら 1 を積む'],
  ['805', 'LTE', '下の値が上の値以下なら 1 を積む'],
];
const byOpcode = new Map(instructions.map((instruction) => [instruction[0], instruction]));

function digit(char) {
  return char >= '0' && char <= '9';
}

function commentAt(source, offset) {
  if (source.startsWith('900200', offset)) return '900200';
  if (source.startsWith('901200', offset)) return '901200';
}

// Highlight complete and partially typed instructions. The CLI owns validation.
function scan(source) {
  const tokens = [];
  const commands = [];
  let cursor = 0;
  function mark(start, type) {
    if (cursor > start) tokens.push({ start, end: cursor, type });
  }
  function take(text, type) {
    if (!source.startsWith(text, cursor)) return false;
    const start = cursor;
    cursor += text.length;
    mark(start, type);
    return true;
  }
  while (cursor < source.length) {
    const start = cursor;
    const comment = commentAt(source, cursor);
    if (comment) {
      const multi = comment === '901200';
      const end = source.indexOf(multi ? comment : '\n', cursor + 6);
      cursor = end === -1 ? source.length : end + (multi ? 6 : 0);
      tokens.push({ start, end: cursor, type: 'comment', closed: multi && end !== -1 });
      continue;
    }
    if (!digit(source[cursor])) {
      cursor++;
      continue;
    }
    if (take('200', 'operator') || take('990', 'macro')) continue;

    cursor++;
    while (cursor - start < 3 && digit(source[cursor]) && !commentAt(source, cursor)) cursor++;
    const opcodeEnd = cursor;
    const instruction = byOpcode.get(source.slice(start, cursor));
    if (instruction) mark(start, 'keyword');
    let complete = cursor - start === 3 && take('200', 'operator');
    if (complete && instruction?.[3] === 'number') {
      complete = false;
      if (take('990', 'macro')) {
        const operand = cursor;
        while (digit(source[cursor]) && !source.startsWith('200', cursor)) cursor++;
        mark(operand, 'number');
        complete = take('200', 'operator');
      }
    } else if (complete && instruction?.[3] === 'string') {
      const operand = cursor;
      // A delimiter can appear inside a length-prefixed byte.
      while (source[cursor] >= '1' && source[cursor] <= '9' && !source.startsWith('200', cursor)) {
        const end = cursor + 1 + Number(source[cursor]);
        cursor++;
        while (cursor < end && digit(source[cursor])) cursor++;
        if (cursor < end) break;
      }
      mark(operand, 'string');
      complete = take('200', 'operator');
    }
    commands.push({ start, end: cursor, opcodeEnd, complete, instruction });
  }
  return { source, tokens, commands };
}

function completionRange({ source, tokens, commands }, offset) {
  if (tokens.some(({ start, end, type, closed }) =>
    type === 'comment' && offset > start && (offset < end || (offset === end && !closed)))) {
    return undefined;
  }
  const command = commands.find(({ start, end }) => start < offset && offset <= end);
  const startOfPrefix = command && offset <= command.opcodeEnd ? command.start : offset;
  if (startOfPrefix > 0 && !/[0-9 \t\r\n\v\f]/.test(source[startOfPrefix - 1])) return undefined;
  if (command) {
    if (offset <= command.opcodeEnd) {
      const { start, end, opcodeEnd, complete, instruction } = command;
      return complete && instruction ? { start, end, opcodeEnd, instruction } : { start, end };
    }
    if (offset < command.end || !command.complete) return undefined;
  }
  return { start: offset, end: offset };
}

function instructionSnippet([opcode, , , operand]) {
  if (operand === 'string') return opcode + '200${1:297298}200$0';
  if (operand === 'number') {
    const defaultValue = opcode === '500' ? '1' : '0';
    return opcode + '200990${1:' + defaultValue + '}200$0';
  }
  return opcode + '200';
}

module.exports = { instructions, scan, completionRange, instructionSnippet };
