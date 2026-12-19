type Digit = '0' | '1' | '2' | '3' | '4' | '5' | '6' | '7' | '8' | '9';
type Opcode = `${Digit}${Digit}${Digit}`;
type OperandKind = 'number' | 'string';
type Instruction = readonly [opcode: Opcode, name: string, description: string, operand?: OperandKind];

export const tokenTypes = ['keyword', 'operator', 'macro', 'number', 'string', 'comment'] as const;
type TokenType = (typeof tokenTypes)[number];
type NonCommentTokenType = Exclude<TokenType, 'comment'>;
const markerTokenTypes = { '200': 'operator', '990': 'macro' } as const;

// Offsets count UTF-16 code units, as the VS Code document does.
export interface TextOffsets {
  readonly start: number;
  readonly end: number;
}

type Token = TextOffsets & (
  | { readonly type: NonCommentTokenType }
  | { readonly type: 'comment'; readonly closed: boolean }
);

interface Command extends TextOffsets {
  readonly opcodeEnd: number;
  readonly complete: boolean;
  readonly tail: CommandTail | undefined;
}

interface CommandTail {
  readonly operand: OperandKind | undefined;
  readonly needsSeparator: boolean;
}

export interface SourceScan {
  readonly source: string;
  readonly tokens: readonly Token[];
  readonly commands: readonly Command[];
}

type CompletionRange = TextOffsets & (
  | { readonly tail?: never; readonly opcodeEnd?: never }
  | { readonly tail: CommandTail; readonly opcodeEnd: number }
);

// Names match the CLI listing. The final field identifies an inline operand.
export const instructions: readonly Instruction[] = [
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
const byOpcode = new Map<string, Instruction>(instructions.map((instruction) => [instruction[0], instruction]));

function digit(char: string): boolean {
  return char >= '0' && char <= '9';
}

function commentAt(source: string, offset: number): '900200' | '901200' | undefined {
  if (source.startsWith('900200', offset)) return '900200';
  if (source.startsWith('901200', offset)) return '901200';
  return undefined;
}

// Stop speculative operand parsing at a plausible existing command. A known
// opcode (or comment) is stronger evidence than a
// partially typed PRINT_STRING opcode.
function commandBoundary(source: string, offset: number): boolean {
  if (commentAt(source, offset)) return true;
  const opcode = source.slice(offset, offset + 3);
  return byOpcode.has(opcode) && (opcode === '000' || source.startsWith('200', offset + 3));
}

// Highlight complete and partially typed instructions. The CLI owns validation.
export function scan(source: string): SourceScan {
  const tokens: Token[] = [];
  const commands: Command[] = [];
  let cursor = 0;
  function mark(start: number, type: NonCommentTokenType): void {
    if (cursor > start) tokens.push({ start, end: cursor, type });
  }
  function take(text: keyof typeof markerTokenTypes): boolean {
    if (!source.startsWith(text, cursor)) return false;
    const start = cursor;
    cursor += text.length;
    mark(start, markerTokenTypes[text]);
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
    if (!digit(source.charAt(cursor))) {
      cursor++;
      continue;
    }
    if (take('200') || take('990')) continue;

    cursor++;
    while (cursor - start < 3 && digit(source.charAt(cursor)) && !commentAt(source, cursor) &&
           !source.startsWith('200', cursor) && !source.startsWith('990', cursor)) cursor++;
    const opcodeEnd = cursor;
    const opcode = source.slice(start, cursor);
    const instruction = byOpcode.get(opcode);
    if (instruction) mark(start, 'keyword');
    const hasSeparator = take('200');
    const partialOpcode = opcode.length < 3;
    let operand = instruction?.[3];
    // An explicit numeric prefix or the unique PRINT_STRING prefix identifies
    // the operand while the opcode is still being edited.
    if (partialOpcode) {
      if (source.startsWith('990', cursor)) operand = 'number';
      else if (opcode === '01' && hasSeparator) operand = 'string';
    }
    let complete = hasSeparator || instruction?.[0] === '000';
    let tail: CommandTail | undefined;
    if (operand === 'number') {
      complete = false;
      if (take('990')) {
        const operandStart = cursor;
        while (digit(source.charAt(cursor)) && !source.startsWith('200', cursor)) cursor++;
        const hasValue = cursor > operandStart;
        mark(operandStart, 'number');
        complete = take('200') && hasValue;
        if (complete) tail = { operand, needsSeparator: !hasSeparator };
      }
    } else if (hasSeparator && operand === 'string') {
      const operandStart = cursor;
      // A delimiter can appear inside a length-prefixed byte. For a partial
      // opcode, never consume a plausible following command as inferred data.
      let protectedBoundary = false;
      while (!source.startsWith('200', cursor)) {
        if (partialOpcode && commandBoundary(source, cursor)) {
          protectedBoundary = true;
          break;
        }
        const width = source.charAt(cursor);
        if (!digit(width) || width === '0') break;
        const end = cursor + 1 + Number(width);
        cursor++;
        while (cursor < end && digit(source.charAt(cursor))) {
          // A damaged length prefix can also precede an intact command.
          if (partialOpcode && commandBoundary(source, cursor)) {
            protectedBoundary = true;
            break;
          }
          cursor++;
        }
        if (protectedBoundary || cursor < end) break;
      }
      // Discard an unsuccessful lookahead before marking any inferred data.
      if (partialOpcode && !protectedBoundary && !source.startsWith('200', cursor)) cursor = operandStart;
      mark(operandStart, 'string');
      complete = take('200');
      if (complete) tail = { operand, needsSeparator: false };
    } else if (hasSeparator) {
      tail = { operand, needsSeparator: false };
    }
    commands.push({ start, end: cursor, opcodeEnd, complete, tail });
  }
  return { source, tokens, commands };
}

export function completionRange({ source, tokens, commands }: SourceScan, offset: number): CompletionRange | undefined {
  if (tokens.some((token) => {
    if (offset <= token.start) return false;
    if (token.type === 'comment') return offset < token.end || (offset === token.end && !token.closed);
    return (token.type === 'operator' || token.type === 'macro') && offset < token.end;
  })) return undefined;
  const command = commands.find(({ start, end, complete }) =>
    start < offset && (offset < end || (offset === end && !complete)));
  const startOfPrefix = command && offset <= command.opcodeEnd ? command.start : offset;
  if (startOfPrefix > 0 && !/[0-9 \t\r\n\v\f]/.test(source.charAt(startOfPrefix - 1))) return undefined;
  if (command) {
    const { start, end, opcodeEnd, tail } = command;
    if (offset > opcodeEnd) return undefined;
    return tail ? { start, end, opcodeEnd, tail } : { start, end };
  }
  return { start: offset, end: offset };
}

export function instructionSnippet([opcode, , , operand]: Instruction): string {
  if (operand === 'string') return opcode + '200${1:297298}200$0';
  if (operand === 'number') {
    const defaultValue = opcode === '500' ? '1' : '0';
    return opcode + '200990${1:' + defaultValue + '}200$0';
  }
  return opcode + '200';
}
