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
  // Complete inferred string, even when highlighting chose a different boundary.
  readonly inferredStringEnd: number | undefined;
  readonly unverifiedSuccessorStart: number | undefined;
}

interface CommandTail {
  readonly operand: OperandKind | undefined;
  readonly needsSeparator: boolean;
}

export interface SourceScan {
  readonly source: string;
  readonly tokens: readonly Token[];
  readonly commands: readonly Command[];
  readonly lookahead: Lookahead;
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

// Each strict command has at most one successor (the CLI's HALT separator
// is greedy). Compute field ends and the first invalid command/EOF backwards,
// once per source version. Every edge advances, including comments/whitespace.
// This avoids rescanning overlapping length-prefixed strings and numbers.
interface SyntaxIndex {
  readonly stringEnds: Uint32Array;
  readonly stringComplete: Uint8Array;
  readonly successorEnds: Uint32Array;
  readonly terminals: Uint32Array;
}

class Lookahead {
  private cached: SyntaxIndex | undefined;
  private byTerminal: Map<number, number[]> | undefined;
  private maxima: Uint32Array | undefined;

  constructor(private readonly source: string) {}

  private index(): SyntaxIndex {
    if (this.cached) return this.cached;
    const source = this.source;
    const n = source.length;
    const stringEnds = new Uint32Array(n + 1);
    const stringComplete = new Uint8Array(n + 1);
    const numberStops = new Uint32Array(n + 1);
    const successorEnds = new Uint32Array(n + 1);
    const terminals = new Uint32Array(n + 1);
    stringEnds[n] = numberStops[n] = terminals[n] = n;
    let nextNonDigit = n;
    let nextLine = n;
    let nextMulti = n;

    for (let i = n - 1; i >= 0; i--) {
      const char = source.charAt(i);
      const isDigit = digit(char);
      const separator = source.startsWith('200', i);
      numberStops[i] = separator || !isDigit ? i : numberStops[i + 1]!;

      // A marker inside a length-prefixed field is just part of its digits.
      if (separator) {
        stringEnds[i] = i + 3;
        stringComplete[i] = 1;
      } else if (!isDigit || char === '0') {
        stringEnds[i] = i;
      } else {
        const next = i + 1 + Number(char);
        if (next > nextNonDigit) {
          stringEnds[i] = nextNonDigit;
        } else {
          stringEnds[i] = stringEnds[next]!;
          stringComplete[i] = stringComplete[next]!;
        }
      }
      if (!isDigit) nextNonDigit = i;

      const comment = commentAt(source, i);
      let end = 0;
      let unclosed = false;
      if (comment) {
        // Preserve a comment being edited even before its closing delimiter.
        unclosed = comment === '901200' && nextMulti === n;
        end = comment === '900200' ? nextLine : unclosed ? n : nextMulti + 6;
        if (comment === '901200') nextMulti = i;
      } else {
        const instruction = byOpcode.get(source.slice(i, i + 3));
        // The CLI rejects reserved markers at *any* digit of the opcode.
        if (instruction && ![i, i + 1, i + 2].some((p) =>
          commentAt(source, p) || source.startsWith('200', p) || source.startsWith('990', p))) {
          let cursor = i + 3;
          const hasSeparator = source.startsWith('200', cursor);
          if (hasSeparator) cursor += 3;
          if (instruction[0] === '000') {
            end = cursor;
          } else if (hasSeparator) {
            if (instruction[3] === 'string') {
              if (stringComplete[cursor]) end = stringEnds[cursor]!;
            } else if (instruction[3] === 'number') {
              if (source.startsWith('990', cursor)) {
                const start = cursor + 3;
                const stop = numberStops[start]!;
                if (stop > start && source.startsWith('200', stop)) end = stop + 3;
              }
            } else {
              end = cursor;
            }
          }
        }
      }
      if (char === '\n') nextLine = i;
      successorEnds[i] = end;
      // The unclosed comment is preserved as a token, but does not prove a
      // syntactically complete alternative suffix.
      terminals[i] = end && !unclosed ? terminals[end]! : /[ \t\r\n\v\f]/.test(char) ? terminals[i + 1]! : i;
    }
    return this.cached = { stringEnds, stringComplete, successorEnds, terminals };
  }

  stringEnd(start: number): { end: number; complete: boolean } {
    const { stringEnds, stringComplete } = this.index();
    return { end: stringEnds[start]!, complete: Boolean(stringComplete[start]) };
  }

  successorEnd(start: number): number | undefined {
    if (start + 3 > this.source.length) return undefined;
    return this.index().successorEnds[start] || undefined;
  }

  terminal(start: number): number {
    return this.index().terminals[start]!;
  }

  // For complete literals, two interpretations can coexist only if their
  // strict command chains rejoin (possibly at EOF or a common syntax error).
  // Since the chains are deterministic and forward-only, equal terminals
  // prove a shared boundary. Accept an independently complete suffix too.
  private firstWithTerminal(start: number, limit: number, terminal: number): number | undefined {
    if (!this.byTerminal) {
      const { successorEnds, terminals } = this.index();
      this.byTerminal = new Map();
      for (let i = 0; i < this.source.length; i++) {
        if (!successorEnds[i]) continue;
        const target = terminals[i]!;
        const positions = this.byTerminal.get(target);
        if (positions) positions.push(i);
        else this.byTerminal.set(target, [i]);
      }
    }
    const positions = this.byTerminal.get(terminal);
    if (!positions) return undefined;
    let lo = 0, hi = positions.length;
    while (lo < hi) {
      const mid = (lo + hi) >>> 1;
      if (positions[mid]! < start) lo = mid + 1;
      else hi = mid;
    }
    const first = positions[lo];
    return first !== undefined && first < limit ? first : undefined;
  }

  // Incomplete literals have no established end boundary. Find the earliest
  // complete command chain covering the failed lookahead. A range-maximum
  // tree avoids repeatedly walking long overlapping candidate ranges.
  private firstReaching(start: number, limit: number): number | undefined {
    const n = this.source.length;
    if (start >= n) return undefined;
    if (!this.maxima) {
      const { successorEnds, terminals } = this.index();
      let leaves = 1;
      while (leaves < n) leaves *= 2;
      const tree = new Uint32Array(2 * leaves);
      for (let i = 0; i < n; i++) if (successorEnds[i]) tree[leaves + i] = terminals[i]!;
      for (let i = leaves - 1; i > 0; i--) tree[i] = Math.max(tree[2 * i]!, tree[2 * i + 1]!);
      this.maxima = tree;
    }
    const tree = this.maxima;
    function find(node: number, left: number, right: number): number | undefined {
      if (right <= start || left >= limit || tree[node]! < limit) return undefined;
      if (right - left === 1) return left;
      const mid = (left + right) / 2;
      return find(node * 2, left, mid) ?? find(node * 2 + 1, mid, right);
    }
    return find(1, 0, tree.length / 2);
  }

  // A valid inferred literal may hide an intact command followed by a
  // separate error. Only an exact operand-start successor is defensible
  // here, and it must not cross the known literal end. Present the raw
  // preservation choice separately, rather than treating it as valid.
  unverifiedSuccessor(start: number, literal: { end: number; complete: boolean }): boolean {
    if (!literal.complete || this.terminal(literal.end) !== this.source.length) return false;
    const end = this.successorEnd(start);
    return end !== undefined && end <= literal.end && this.terminal(start) !== this.source.length;
  }

  alternativeBoundary(start: number, literal: { end: number; complete: boolean }): number | undefined {
    const limit = Math.max(start + 1, literal.end);
    const terminal = literal.complete ? this.terminal(literal.end) : undefined;
    // If the inferred literal or its continuation is already malformed,
    // an intact command immediately after the separator is stronger than
    // a speculative boundary inside its operand. An unrelated later error
    // must not make us delete part of that command.
    if (terminal !== this.source.length && this.successorEnd(start) !== undefined) return start;
    if (terminal === undefined) return this.firstReaching(start, limit);
    const same = this.firstWithTerminal(start, limit, terminal);
    const finished = this.firstWithTerminal(start, limit, this.source.length);
    if (same === undefined) return finished;
    return finished === undefined ? same : Math.min(same, finished);
  }
}

// Highlight complete and partially typed instructions. The CLI owns validation.
export function scan(source: string): SourceScan {
  const tokens: Token[] = [];
  const commands: Command[] = [];
  const lookahead = new Lookahead(source);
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
    // Infer only operand kinds compatible with the typed opcode prefix.
    // A leading 990 can be data in a length-prefixed string, too.
    if (partialOpcode) {
      if (source.startsWith('990', cursor) && instructions.some(([code, , , kind]) =>
        code.startsWith(opcode) && kind === 'number')) operand = 'number';
      else if ('010'.startsWith(opcode) && hasSeparator) operand = 'string';
    }
    let complete = hasSeparator || instruction?.[0] === '000';
    let tail: CommandTail | undefined;
    let inferredStringEnd: number | undefined;
    let unverifiedSuccessorStart: number | undefined;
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
      const literal = lookahead.stringEnd(operandStart);
      if (partialOpcode && literal.complete) inferredStringEnd = literal.end;
      // In ambiguous partial input, prefer highlighting the complete
      // successor. Completion can independently restore the intact literal.
      if (partialOpcode && lookahead.unverifiedSuccessor(operandStart, literal)) {
        unverifiedSuccessorStart = operandStart;
      }
      const boundary = partialOpcode && unverifiedSuccessorStart === undefined
        ? lookahead.alternativeBoundary(operandStart, literal) : undefined;
      if (boundary !== undefined) {
        cursor = boundary;
      } else if (!partialOpcode || literal.complete) {
        cursor = literal.complete ? literal.end - 3 : literal.end;
      }
      mark(operandStart, 'string');
      complete = take('200');
      if (complete) tail = { operand, needsSeparator: false };
    } else if (hasSeparator) {
      tail = { operand, needsSeparator: false };
    }
    commands.push({ start, end: cursor, opcodeEnd, complete, tail, inferredStringEnd, unverifiedSuccessorStart });
  }
  return { source, tokens, commands, lookahead };
}

// A prefix typed immediately before an intact instruction can be greedily
// scanned as part of that instruction (or even as a reserved marker).
// Only consider prefixes at lexical starts, never inside real operands.
function insertedPrefix({ source, tokens, commands, lookahead }: SourceScan, offset: number): TextOffsets | undefined {
  const successor = lookahead.successorEnd(offset);
  if (successor === undefined) return undefined;
  for (const width of [2, 1]) {
    const start = offset - width;
    if (start < 0 || (start > 0 && !/[0-9 \t\r\n\v\f]/.test(source.charAt(start - 1))) ||
        !instructions.some(([opcode]) => opcode.startsWith(source.slice(start, offset)))) continue;
    // A bare HALT can precede a new prefix which looks like its optional
    // separator. Consider this boundary only if the greedy original parse
    // cannot already account for the overlapping successor.
    const halt = commands.find((command) => command.opcodeEnd === start &&
      command.end === start + 3 && source.slice(command.start, start) === '000');
    if (lookahead.terminal(halt?.start ?? start) >= successor) continue;
    if (halt || commands.some((command) => command.start === start) ||
        (tokens.some((token) => token.start === start && (token.type === 'operator' || token.type === 'macro')) &&
          !commands.some((command) => command.start < start && start < command.end))) {
      return { start, end: offset };
    }
  }
  return undefined;
}

export function completionRange(syntax: SourceScan, offset: number): CompletionRange | undefined {
  const { source, tokens, commands } = syntax;
  if (tokens.some((token) => token.type === 'comment' && offset > token.start &&
      (offset < token.end || (offset === token.end && !token.closed)))) return undefined;
  const inserted = insertedPrefix(syntax, offset);
  if (inserted) return inserted;
  if (tokens.some((token) => offset > token.start && offset < token.end &&
      (token.type === 'operator' || token.type === 'macro'))) return undefined;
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

export interface CompletionEdit extends TextOffsets {
  readonly instruction: Instruction;
  readonly text: string;
  readonly snippet: boolean;
  readonly alternative?: boolean;
  readonly unverified?: boolean;
  readonly replacesInferredString?: boolean;
}

export function completionEdits(syntax: SourceScan, offset: number): CompletionEdit[] {
  const range = completionRange(syntax, offset);
  if (!range) return [];
  const { start, end, tail, opcodeEnd } = range;
  const prefix = syntax.source.slice(start, offset);
  const edits: CompletionEdit[] = [];
  const command = syntax.commands.find((candidate) => candidate.start === start &&
    candidate.opcodeEnd >= offset && end >= candidate.opcodeEnd + 3);
  for (const instruction of instructions) {
    const [opcode, , , operand] = instruction;
    if (!opcode.startsWith(prefix)) continue;
    const snippet = { instruction, start, end, text: instructionSnippet(instruction), snippet: true };
    const unverified = command?.unverifiedSuccessorStart;
    // Use the inferred argument of this exact command, rather than matching
    // a particular textual prefix. Both 0 and 01 can restore PRINT_STRING.
    if (opcode === '010' && command?.inferredStringEnd !== undefined) {
      edits.push({ instruction, start, end: command.opcodeEnd, text: opcode, snippet: false });
      if (end < command.inferredStringEnd) edits.push({ ...snippet, alternative: true });
    } else if (tail && tail.operand === operand) {
      edits.push({ instruction, start, end: opcodeEnd, text: tail.needsSeparator ? opcode + '200' : opcode, snippet: false });
    } else {
      edits.push(unverified === undefined ? snippet : { ...snippet, replacesInferredString: true });
    }
    if (unverified !== undefined) {
      edits.push({ ...snippet, end: unverified, alternative: true, unverified: true });
    }
  }
  return edits;
}

export function instructionSnippet([opcode, , , operand]: Instruction): string {
  if (operand === 'string') return opcode + '200${1:297298}200$0';
  if (operand === 'number') {
    const defaultValue = opcode === '500' ? '1' : '0';
    return opcode + '200990${1:' + defaultValue + '}200$0';
  }
  return opcode + '200';
}
