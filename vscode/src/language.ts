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
  readonly hasSeparator: boolean;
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
  // True only when every lexical command is complete and recognized.
  readonly strict: boolean;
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

// A known opcode can parse its own operand directly. Only ambiguous partial
// opcodes need the index of overlapping interpretations.
function readStringEnd(source: string, start: number): { end: number; complete: boolean } {
  let cursor = start;
  while (cursor < source.length) {
    if (source.startsWith('200', cursor)) return { end: cursor + 3, complete: true };
    const width = source.charAt(cursor);
    if (!digit(width) || width === '0') break;
    cursor++;
    for (let i = 0; i < Number(width); i++, cursor++) {
      if (!digit(source.charAt(cursor))) return { end: cursor, complete: false };
    }
  }
  return { end: cursor, complete: false };
}

function whitespace(char: string): boolean {
  return /[ \t\r\n\v\f]/.test(char);
}

function opcodeAt(source: string, start: number): Instruction | undefined {
  const instruction = byOpcode.get(source.slice(start, start + 3));
  if (!instruction) return undefined;
  for (let i = start; i < start + 3; i++) {
    if (commentAt(source, i) || source.startsWith('200', i) || source.startsWith('990', i)) return undefined;
  }
  return instruction;
}

// Raw lexical boundaries are useful for preserving existing text, but are
// not sufficient evidence that digits inside a literal form a valid command.
function safeNumber(source: string, opcode: Opcode, start: number, stop: number): boolean {
  if (opcode === '500') return true;
  if (stop - start > 63) return false;
  if (opcode === '510' || opcode === '511') return Number(source.slice(start, stop)) <= 255;
  // Nonzero jump addresses depend on the exact replacement and byte offsets.
  // Do not speculate on them; the native CLI validates existing jumps.
  return /^0+$/.test(source.slice(start, stop)) &&
    !commentAt(source, 0) && (opcodeAt(source, 0) !== undefined ||
      source.startsWith('01200') || source.startsWith('0200'));
}

function localSuccessorEnd(source: string, start: number): number | undefined {
  const comment = commentAt(source, start);
  if (comment) {
    const end = source.indexOf(comment === '900200' ? '\n' : comment, start + 6);
    return end < 0 ? (comment === '900200' ? source.length : undefined) : end + (comment === '901200' ? 6 : 0);
  }
  const instruction = opcodeAt(source, start);
  if (!instruction) return undefined;
  let cursor = start + 3;
  const separator = source.startsWith('200', cursor);
  if (separator) cursor += 3;
  if (instruction[0] === '000') return cursor;
  if (!separator) return undefined;
  if (instruction[3] === 'string') {
    const literal = readStringEnd(source, cursor);
    return literal.complete ? literal.end : undefined;
  }
  if (instruction[3] === 'number') {
    if (!source.startsWith('990', cursor)) return undefined;
    const first = cursor += 3;
    while (digit(source.charAt(cursor)) && !source.startsWith('200', cursor)) cursor++;
    return cursor > first && source.startsWith('200', cursor) ? cursor + 3 : undefined;
  }
  return cursor;
}

// Speculative alternate boundaries normally use the conservative index
// below. When a locally plausible direct chain crosses a range-invalid
// string and contains a jump, the exact replacement determines which
// byte positions exist. Validate that *actual* UTF-8 command stream, not the malformed
// input or a different instruction template. Walk each field once.
function validUtf8CommandStream(source: string): boolean {
  if (source.includes('\0')) return false;
  const positions = new Set<number>();
  const jumps: number[] = [];
  let cursor = 0, bytes = 0;
  while (cursor < source.length) {
    if (whitespace(source.charAt(cursor))) {
      cursor++;
      bytes++;
      continue;
    }
    const end = localSuccessorEnd(source, cursor);
    if (end === undefined) return false;
    if (!commentAt(source, cursor)) {
      const instruction = opcodeAt(source, cursor);
      if (!instruction) return false;
      positions.add(bytes);
      const [opcode, , , operand] = instruction;
      if (operand === 'string') {
        for (let field = cursor + 6; field < end - 3;) {
          const next = field + 1 + Number(source.charAt(field));
          if (Number(source.slice(field + 1, next)) > 255) return false;
          field = next;
        }
      } else if (operand === 'number' && opcode !== '500') {
        const start = cursor + 9;
        if (end - 3 - start > 63) return false;
        const value = Number(source.slice(start, end - 3));
        if (!Number.isSafeInteger(value)) return false;
        if (opcode === '510' || opcode === '511') {
          if (value > 255) return false;
        } else {
          jumps.push(value);
        }
      }
    }
    bytes += Buffer.byteLength(source.slice(cursor, end), 'utf8');
    cursor = end;
  }
  // The CLI includes EOF in its jump-target table.
  positions.add(bytes);
  return jumps.every((target) => positions.has(target));
}

// Each strict command has at most one successor (the CLI's HALT separator
// is greedy). Compute field ends and the first invalid command/EOF backwards,
// once per source version. Every edge advances, including comments/whitespace.
// This avoids rescanning overlapping length-prefixed strings and numbers.
interface SyntaxIndex {
  readonly stringEnds: Uint32Array;
  readonly stringComplete: Uint8Array;
  readonly stringSafe: Uint8Array;
  readonly successorEnds: Uint32Array;
  readonly terminals: Uint32Array;
  readonly safeEdges: Uint32Array;
  readonly safeTerminals: Uint32Array;
}

class Lookahead {
  private cached: SyntaxIndex | undefined;
  private byTerminal: Map<number, number[]> | undefined;
  private maxima: Uint32Array | undefined;
  private ancestry: { entry: Uint32Array; exit: Uint32Array } | undefined;

  constructor(private readonly source: string) {}

  private index(): SyntaxIndex {
    if (this.cached) return this.cached;
    const source = this.source;
    const n = source.length;
    const stringEnds = new Uint32Array(n + 1);
    const stringComplete = new Uint8Array(n + 1);
    // Lexical completeness is useful for highlighting erroneous operands,
    // but only byte-range-valid strings can verify a speculative boundary.
    const stringSafe = new Uint8Array(n + 1);
    const numberStops = new Uint32Array(n + 1);
    const successorEnds = new Uint32Array(n + 1);
    const terminals = new Uint32Array(n + 1);
    const safeEdges = new Uint32Array(n + 1);
    const safeTerminals = new Uint32Array(n + 1);
    stringEnds[n] = numberStops[n] = terminals[n] = safeTerminals[n] = n;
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
        stringSafe[i] = stringComplete[i] = 1;
      } else if (!isDigit || char === '0') {
        stringEnds[i] = i;
      } else {
        const next = i + 1 + Number(char);
        if (next > nextNonDigit) {
          stringEnds[i] = nextNonDigit;
        } else {
          stringEnds[i] = stringEnds[next]!;
          stringComplete[i] = stringComplete[next]!;
          stringSafe[i] = stringSafe[next] && Number(source.slice(i + 1, next)) <= 255 ? 1 : 0;
        }
      }
      if (!isDigit) nextNonDigit = i;

      const comment = commentAt(source, i);
      let end = 0;
      let unclosed = false;
      let safe = true;
      if (comment) {
        // Preserve a comment being edited even before its closing delimiter.
        unclosed = comment === '901200' && nextMulti === n;
        end = comment === '900200' ? nextLine : unclosed ? n : nextMulti + 6;
        if (comment === '901200') nextMulti = i;
      } else {
        const instruction = opcodeAt(source, i);
        if (instruction) {
          let cursor = i + 3;
          const hasSeparator = source.startsWith('200', cursor);
          if (hasSeparator) cursor += 3;
          if (instruction[0] === '000') {
            end = cursor;
          } else if (hasSeparator) {
            if (instruction[3] === 'string') {
              if (stringComplete[cursor]) end = stringEnds[cursor]!;
              safe = Boolean(stringSafe[cursor]);
            } else if (instruction[3] === 'number') {
              if (source.startsWith('990', cursor)) {
                const start = cursor + 3;
                const stop = numberStops[start]!;
                if (stop > start && source.startsWith('200', stop)) {
                  end = stop + 3;
                  safe = safeNumber(source, instruction[0], start, stop);
                }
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
      const edge = end && !unclosed ? end : whitespace(char) ? i + 1 : 0;
      terminals[i] = edge ? terminals[edge]! : i;
      safeEdges[i] = safe ? edge : 0;
      safeTerminals[i] = safe && edge ? safeTerminals[edge]! : i;
    }
    return this.cached = { stringEnds, stringComplete, stringSafe, successorEnds, terminals, safeEdges, safeTerminals };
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

  safeTerminal(start: number): number {
    return this.index().safeTerminals[start]!;
  }

  isSafeString(start: number): boolean {
    return Boolean(this.index().stringSafe[start]);
  }

  crossesInvalidString(start: number): boolean {
    // Crossing the inferred string boundary is local evidence for an
    // alternative; completeness through EOF is checked on the actual edit,
    // not required merely to offer the non-destructive candidate.
    const literal = this.stringEnd(start);
    if (!literal.complete || this.isSafeString(start) || commentAt(this.source, start) ||
        this.successorEnd(start) === undefined || this.safeTerminal(start) === this.source.length) return false;
    return (this.lexicalChainBoundary(start, literal.end) ?? 0) > literal.end;
  }

  reachesExactBoundary(start: number, limit: number): boolean {
    return this.lexicalChainBoundary(start, limit) === limit;
  }

  private lexicalChainBoundary(start: number, limit: number): number | undefined {
    const { successorEnds } = this.index();
    let cursor = start;
    while (cursor < limit) {
      const next = successorEnds[cursor] || (whitespace(this.source.charAt(cursor)) ? cursor + 1 : 0);
      if (!next) return undefined;
      cursor = next;
    }
    return cursor;
  }

  private standaloneCommandsCrossComment(start: number, literalEnd: number): boolean {
    // A leading comment can itself be a range-invalid length-prefixed
    // field. Do not use that ambiguity as proof of a standalone command.
    if (commentAt(this.source, start) || this.isSafeString(start) ||
        this.safeTerminal(start) !== this.source.length) return false;
    const { safeEdges, successorEnds } = this.index();
    if (!successorEnds[start]) return false;
    let cursor = start;
    while (cursor < literalEnd) {
      const next = safeEdges[cursor]!;
      if (!next) return false;
      if (next > literalEnd) return commentAt(this.source, cursor) === '901200';
      cursor = next;
    }
    return false;
  }

  // The numeric scanner stops at the first 200. On malformed input, that
  // marker can actually belong to a successor. Prefer the interpretation
  // preserving the longest independently parsable suffix. If the original
  // continuation is established, only offer a separate exact-boundary
  // interpretation, never one consuming it.
  numberBoundary(start: number, end: number, complete: boolean,
      allowAlternative: boolean): { boundary: number; alternative: boolean; unverified: boolean } | undefined {
    let possible = false;
    for (let i = start; i < end; i++) {
      if (opcodeAt(this.source, i) || commentAt(this.source, i)) { possible = true; break; }
    }
    if (!possible) return undefined;
    const originalTerminal = this.terminal(end);
    if (originalTerminal === this.source.length && complete && !allowAlternative) return undefined;
    const established = originalTerminal === this.source.length || this.hasEstablishedContinuation(end);
    const allowExactAlternative = allowAlternative || !complete;
    if (established) {
      const boundary = allowExactAlternative ? this.exactBoundary(start, end) : undefined;
      if (boundary !== undefined && boundary < end) {
        // If the greedy continuation works, both interpretations are valid.
        // An incomplete numeric value can still have an overlapping bare HALT.
        return { boundary, alternative: true, unverified: originalTerminal !== this.source.length };
      }
      if (originalTerminal === this.source.length) return undefined;
    }
    let boundary: number | undefined;
    let bestTerminal = originalTerminal;
    let bestSafe = false;
    const { safeTerminals } = this.index();
    for (let i = start; i < end; i++) {
      if (this.successorEnd(i) === undefined) continue;
      const terminal = this.terminal(i);
      const safe = safeTerminals[i] === this.source.length;
      if (terminal > bestTerminal || (terminal === bestTerminal && boundary !== undefined && safe && !bestSafe)) {
        boundary = i;
        bestTerminal = terminal;
        bestSafe = safe;
      }
    }
    if (boundary === undefined) {
      // A locally intact command can end exactly where the greedy number
      // ends, leaving both interpretations at the same later syntax error.
      // Preserve that separate interpretation even though neither suffix
      // reaches EOF. A complete recognized number with real separators,
      // however, must not be reinterpreted merely because a later line fails.
      const exact = !established && allowExactAlternative ? this.exactBoundary(start, end) : undefined;
      return exact === undefined ? undefined : { boundary: exact, alternative: true, unverified: true };
    }
    return { boundary, alternative: false, unverified: !bestSafe };
  }


  // Equal terminal positions are not enough: a comment or operand could
  // consume the established next command and end at exactly the same EOF.
  // In the reverse forest of strict, forward-only edges, reaching a specific
  // boundary is equivalent to membership in its subtree. Index that relation
  // once in linear time, without recursively walking long command chains.
  private exactBoundary(start: number, limit: number): number | undefined {
    const { safeEdges, successorEnds } = this.index();
    if (!this.ancestry) {
      const n = this.source.length;
      const child = new Uint32Array(n + 1);
      const sibling = new Uint32Array(n + 1);
      const entry = new Uint32Array(n + 1);
      const exit = new Uint32Array(n + 1);
      for (let i = 0; i < n; i++) {
        const parent = safeEdges[i]!;
        if (!parent) continue;
        sibling[i] = child[parent]!;
        child[parent] = i + 1;
      }
      let clock = 0;
      for (let root = 0; root <= n; root++) {
        if (safeEdges[root]) continue;
        let node = root;
        entry[node] = clock++;
        for (;;) {
          if (child[node]) {
            node = child[node]! - 1;
            entry[node] = clock++;
          } else {
            for (;;) {
              exit[node] = clock;
              if (node === root) break;
              if (sibling[node]) {
                node = sibling[node]! - 1;
                entry[node] = clock++;
                break;
              }
              node = safeEdges[node]!;
            }
            if (node === root) break;
          }
        }
      }
      this.ancestry = { entry, exit };
    }
    const { entry, exit } = this.ancestry;
    // The scanner advances to the selected boundary (or to the literal end),
    // so these candidate ranges are disjoint across complete literal queries.
    for (let i = start; i < limit; i++) {
      if (successorEnds[i] && safeEdges[i] &&
          entry[limit]! <= entry[i]! && entry[i]! < exit[limit]!) return i;
    }
    return undefined;
  }

  private firstWithTerminal(start: number, limit: number, terminal: number): number | undefined {
    if (!this.byTerminal) {
      const { successorEnds, safeEdges, safeTerminals } = this.index();
      this.byTerminal = new Map();
      for (let i = 0; i < this.source.length; i++) {
        if (!successorEnds[i] || !safeEdges[i]) continue;
        const target = safeTerminals[i]!;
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
      const { successorEnds, safeEdges, safeTerminals } = this.index();
      let leaves = 1;
      while (leaves < n) leaves *= 2;
      const tree = new Uint32Array(2 * leaves);
      for (let i = 0; i < n; i++) if (successorEnds[i] && safeEdges[i]) tree[leaves + i] = safeTerminals[i]!;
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
    // The inferred operand and the direct successor are local evidence;
    // an unrelated error after either interpretation cannot negate them.
    if (!literal.complete) return false;
    const end = this.successorEnd(start);
    if (end === undefined || end > literal.end || this.index().safeTerminals[start] === this.source.length) return false;
    // Even a raw/unverified choice must not consume an established successor.
    const { successorEnds } = this.index();
    let cursor = start;
    while (cursor < literal.end) {
      const next = successorEnds[cursor] || (whitespace(this.source.charAt(cursor)) ? cursor + 1 : 0);
      if (!next) return true; // Preserve the unrelated malformed remainder.
      cursor = next;
    }
    return cursor === literal.end;
  }

  // A known literal continuation is evidence independent of the alternative
  // lexical chain, including a real next command followed by a later error.
  hasEstablishedContinuation(end: number): boolean {
    if (this.terminal(end) === this.source.length) return true;
    let next = end;
    while (whitespace(this.source.charAt(next))) next++;
    return this.successorEnd(next) !== undefined;
  }

  alternativeBoundary(start: number, literal: { end: number; complete: boolean }): number | undefined {
    const limit = Math.max(start + 1, literal.end);
    // Incomplete fields have no confirmed end: preserve an intact direct
    // successor even when the document has other syntax errors.
    if (!literal.complete) {
      if (this.successorEnd(start) !== undefined) return start;
      return this.firstReaching(start, limit);
    }
    // A complete established continuation must remain byte-for-byte intact.
    // A speculative chain must reach the literal end itself, not merely EOF.
    if (this.hasEstablishedContinuation(literal.end)) {
      // A range-invalid field may consume a real opcode and the opening
      // delimiter of a block comment, leaving an accidental second comment
      // opener as its apparent continuation. Prefer the independently safe
      // command chain in this narrow case.
      if (this.standaloneCommandsCrossComment(start, literal.end)) return start;
      return this.exactBoundary(start, literal.end);
    }
    // The inferred literal ends inside another command or malformed input.
    // Keep an intact direct successor; otherwise require an independently
    // complete and statically safe alternative.
    if (this.successorEnd(start) !== undefined) return start;
    return this.firstWithTerminal(start, limit, this.source.length);
  }
}

// Highlight complete and partially typed instructions. The CLI owns validation.
export function scan(source: string): SourceScan {
  const tokens: Token[] = [];
  const commands: Command[] = [];
  const lookahead = new Lookahead(source);
  let strict = true;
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
      if (multi && end === -1) strict = false;
      tokens.push({ start, end: cursor, type: 'comment', closed: multi && end !== -1 });
      continue;
    }
    if (!digit(source.charAt(cursor))) {
      if (!whitespace(source.charAt(cursor))) strict = false;
      cursor++;
      continue;
    }
    if (take('200') || take('990')) {
      strict = false;
      continue;
    }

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
    // A complete opcode with a real separator consumes its operand once.
    // Without that separator, a failed speculative read may leave the cursor
    // at the same place and overlap many later reads. Share the lazy index
    // for *all* speculative reads, not just one- or two-digit opcodes.
    const stringLiteral = operand === 'string'
      ? hasSeparator && !partialOpcode ? readStringEnd(source, cursor) : lookahead.stringEnd(cursor)
      : undefined;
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
    } else if (stringLiteral && (hasSeparator || stringLiteral.complete)) {
      const operandStart = cursor;
      const literal = stringLiteral;
      const ambiguous = partialOpcode || (!hasSeparator &&
        lookahead.successorEnd(operandStart) !== undefined && lookahead.terminal(operandStart) > operandStart);
      if (ambiguous && literal.complete) inferredStringEnd = literal.end;
      // In ambiguous partial input, prefer highlighting the complete
      // successor. Completion can independently restore the intact literal.
      if (ambiguous && lookahead.unverifiedSuccessor(operandStart, literal)) {
        unverifiedSuccessorStart = operandStart;
      }
      const boundary = ambiguous && unverifiedSuccessorStart === undefined
        ? lookahead.alternativeBoundary(operandStart, literal) : undefined;
      if (boundary !== undefined) {
        cursor = boundary;
      } else if (!partialOpcode || literal.complete) {
        cursor = literal.complete ? literal.end - 3 : literal.end;
      }
      mark(operandStart, 'string');
      complete = take('200');
      if (complete) tail = { operand: 'string', needsSeparator: !hasSeparator };
    } else if (hasSeparator) {
      tail = { operand, needsSeparator: false };
    }
    if (!instruction || !complete || (!hasSeparator && instruction[0] !== '000')) strict = false;
    commands.push({ start, end: cursor, opcodeEnd, hasSeparator, complete, tail, inferredStringEnd, unverifiedSuccessorStart });
  }
  return { source, strict, tokens, commands, lookahead };
}

// A prefix typed immediately before an intact instruction can be greedily
// scanned as part of that instruction (or even as a reserved marker).
// Only consider prefixes at lexical starts, never inside real operands.
function insertedPrefix({ source, strict, tokens, commands, lookahead }: SourceScan, offset: number): TextOffsets | undefined {
  for (const width of [2, 1]) {
    const start = offset - width;
    if (start < 0 || (start > 0 && !/[0-9 \t\r\n\v\f]/.test(source.charAt(start - 1))) ||
        !instructions.some(([opcode]) => opcode.startsWith(source.slice(start, offset)))) continue;
    // A bare HALT can precede a new prefix which looks like its optional
    // separator. Consider this boundary only if the greedy original parse
    // cannot already account for the overlapping successor.
    const halt = commands.find((command) => command.opcodeEnd === start &&
      command.end === start + 3 && source.slice(command.start, start) === '000');
    if (!(halt || commands.some((command) => command.start === start) ||
        (tokens.some((token) => token.start === start && (token.type === 'operator' || token.type === 'macro')) &&
          !commands.some((command) => command.start < start && start < command.end)))) continue;
    const successor = localSuccessorEnd(source, offset);
    if (successor === undefined) return undefined;
    let cursor = halt?.start ?? start;
    while (cursor < successor) {
      if (whitespace(source.charAt(cursor))) cursor++;
      else {
        const end = localSuccessorEnd(source, cursor);
        if (end === undefined) break;
        cursor = end;
      }
    }
    if (cursor < successor) return { start, end: offset };
    // Bare HALTs admit overlapping three-zero interpretations. The greedy
    // parse may cover the first intact successor, yet leave stray digits at
    // a later boundary. Prefer the insertion if it accounts for more of
    // the local suffix than the greedy parse, even with a later error.
    if (!strict && (halt || (source.startsWith('000', start) && !source.startsWith('200', start + 3))) &&
        lookahead.terminal(offset) > lookahead.terminal(halt?.start ?? start)) {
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
  readonly replacesInferredOperand?: boolean;
  readonly restoresMissingSeparator?: boolean;
  readonly preservesSuccessor?: boolean;
  readonly requiresOperandEdit?: boolean;
}

interface StringRecovery {
  // End of the intended opcode prefix, which can differ from the greedy scan.
  readonly operandStart: number;
  readonly literalEnd: number;
  readonly replacementEnd: number;
  readonly alternative: boolean;
  readonly unverifiedSuccessorStart?: number;
}

// A missing separator is a separate interpretation, not a property of the
// greedy command range. Keep the recovered literal and conversion boundaries
// together so every candidate uses the same evidence.
function missingStringRecoveries(syntax: SourceScan, range: CompletionRange,
    command: Command | undefined, offset: number): StringRecovery[] {
  const { source, lookahead } = syntax;
  const { start, tail } = range;
  const prefix = source.slice(start, offset);
  if (!prefix || prefix.length >= 3 || !'010'.startsWith(prefix)) return [];
  const scannedOpcode = command && source.slice(start, command.opcodeEnd);
  // Only a real separator plus a complete recognized command (or bare
  // HALT) establishes an opcode boundary. 0 + the literal 10200 can even
  // resemble 010200 with a separator but no argument. Respect an actual
  // separator after a still-partial opcode, which is already inferred by scan.
  if (command && scannedOpcode && (scannedOpcode === '000' ||
      (command.hasSeparator && scannedOpcode.length < 3 && '010'.startsWith(scannedOpcode)))) return [];
  const knownCommand = !!(command && scannedOpcode && command.hasSeparator &&
    command.complete && byOpcode.has(scannedOpcode));
  // A locally complete command remains the default. But if its suffix is
  // malformed, a missing-separator interpretation completing the entire
  // suffix may be useful as a separate, explicitly labeled repair. Never
  // build the lookahead index for ordinary fully valid documents.
  if (knownCommand && (syntax.strict || lookahead.terminal(start) === source.length)) return [];

  const inserted = insertedPrefix(syntax, offset) !== undefined;
  const establishedEnd = command?.inferredStringEnd ??
    (tail?.operand === 'string' && tail.needsSeparator ? command?.end : undefined);
  const starts = [offset];
  // If the caret is within a partially typed 01, its second digit can still
  // be part of the intended opcode. Never extend an actual insertion range.
  if (!inserted && offset === start + 1 && source.startsWith('01', start) &&
      establishedEnd === undefined) starts.push(start + 2);

  const recoveries: StringRecovery[] = [];
  for (const operandStart of starts) {
    if (source.startsWith('200', operandStart)) continue;
    const literal = lookahead.stringEnd(operandStart);
    if (!literal.complete) continue;
    if (knownCommand && command &&
        (lookahead.terminal(literal.end) !== source.length ||
          (literal.end > command.end && lookahead.successorEnd(command.end) !== undefined))) continue;
    // If a real separator belongs to an unfinished 010, do not reinterpret
    // it as the end of a NUL literal unless a continuation is independently
    // established. Otherwise leave normal unfinished-operand repair intact.
    if (command?.hasSeparator && scannedOpcode === '010' && !command.complete &&
        !lookahead.hasEstablishedContinuation(literal.end)) continue;
    // When another complete interpretation is already established, both
    // must meet at its exact continuation, not just a common EOF.
    const knownEnd = establishedEnd ?? recoveries[0]?.literalEnd;
    if (knownEnd !== undefined && literal.end !== knownEnd) continue;
    const unverified = lookahead.unverifiedSuccessor(operandStart, literal);
    let preserveInsertion = inserted;
    if (inserted) {
      // A valid exact successor remains the default. A raw chain that fails
      // or crosses the literal end cannot override a confirmed continuation.
      // Preserve a non-crossing but unverified raw chain only as an explicit
      // choice; never silently hide the established next instruction.
      let cursor = offset;
      while (cursor < literal.end) {
        const next = whitespace(source.charAt(cursor)) ? cursor + 1 : localSuccessorEnd(source, cursor);
        if (next === undefined) break;
        cursor = next;
      }
      // An invalid inferred byte value is not evidence for taking an intact
      // command and the opening delimiter of its following comment. Unlike
      // a speculative leading comment, an independent safe command chain
      // here proves the actual insertion before that command.
      if (cursor > literal.end && !commentAt(source, offset) &&
          lookahead.safeTerminal(offset) === source.length && !lookahead.isSafeString(operandStart)) continue;
      if (cursor !== literal.end || unverified) {
        if (!lookahead.hasEstablishedContinuation(literal.end)) continue;
        preserveInsertion = false;
      }
    }
    // If the very successor that justified a real insertion was disproved,
    // do not replace it with a different speculative command inside the data.
    const boundary = knownCommand || unverified || (inserted && !preserveInsertion) ? undefined :
      lookahead.alternativeBoundary(operandStart, literal);
    recoveries.push({
      operandStart, literalEnd: literal.end, replacementEnd: boundary ?? literal.end,
      alternative: (!knownCommand && (preserveInsertion || establishedEnd !== undefined)) || recoveries.length > 0,
      ...(unverified ? { unverifiedSuccessorStart: operandStart } : {}),
    });
  }
  return recoveries;
}

interface NumberRecovery {
  readonly preservesSuccessor?: boolean;
  readonly value: string;
  readonly boundary: number;
  readonly alternative: boolean;
  readonly unverified: boolean;
}

function numberRecoveries(syntax: SourceScan, command: Command | undefined): NumberRecovery[] {
  if (!command) return [];
  const { source, lookahead } = syntax;
  const { opcodeEnd, hasSeparator, complete, end, start } = command;
  const prefix = source.slice(start, opcodeEnd);
  if (!instructions.some(([opcode, , , kind]) => opcode.startsWith(prefix) && kind === 'number')) return [];
  const marker = opcodeEnd + (hasSeparator ? 3 : 0);
  if (!source.startsWith('990', marker)) return [];
  const valueStart = marker + 3;
  // A recognized complete command in an already valid document is authoritative.
  const recognized = byOpcode.has(prefix);
  if (recognized && complete && hasSeparator && syntax.strict) return [];
  const hasTerminator = complete || source.startsWith('200', valueStart);
  const stop = hasTerminator ? end - 3 : end;
  if (stop < valueStart) return [];
  // The first 200 can straddle the value's last 2/20 and a successor's
  // leading zeroes. A potential successor may begin INSIDE that marker.
  const inferred = lookahead.numberBoundary(valueStart, end, complete, !recognized || !hasSeparator);
  const fallback: NumberRecovery | undefined = !complete && stop > valueStart ? {
    value: source.slice(valueStart, stop), boundary: stop, alternative: false,
    unverified: !lookahead.hasEstablishedContinuation(stop),
  } : undefined;
  if (!inferred) return fallback ? [fallback] : [];
  const recovered: NumberRecovery = { value: source.slice(valueStart, inferred.boundary), preservesSuccessor: true, ...inferred };
  if (!inferred.alternative) return [recovered];
  // A real value with no terminator may itself end in a valid bare HALT.
  // Retain both interpretations; if there was no value, only recovery works.
  if (fallback) return [fallback, recovered];
  return [{ ...recovered, alternative: complete }];
}

function repairedNumberEdit(instruction: Instruction, start: number, recovery: NumberRecovery): CompletionEdit {
  const [opcode, , , operand] = instruction;
  const base = { instruction, start, end: recovery.boundary, alternative: recovery.alternative,
    ...(recovery.unverified ? { unverified: true } : {}),
    ...(recovery.preservesSuccessor ? { preservesSuccessor: true } : {}) };
  if (operand !== 'number' || !recovery.value) {
    return { ...base, replacesInferredOperand: !!recovery.value,
      text: instructionSnippet(instruction), snippet: true };
  }
  const value = recovery.value;
  if ((opcode === '510' || opcode === '511') && !safeNumber(value, opcode, 0, value.length)) {
    return { ...base, text: opcode + '200990${1:' + value + '}200$0', snippet: true, requiresOperandEdit: true };
  }
  return { ...base, text: opcode + '200990' + value + '200', snippet: false, restoresMissingSeparator: true };
}

export function completionEdits(syntax: SourceScan, offset: number, encoding = 'utf8'): CompletionEdit[] {
  const range = completionRange(syntax, offset);
  if (!range) return [];
  const { start, end, tail, opcodeEnd } = range;
  const prefix = syntax.source.slice(start, offset);
  const edits: CompletionEdit[] = [];
  const command = syntax.commands.find((candidate) => candidate.start === start &&
    candidate.opcodeEnd >= offset && end >= candidate.opcodeEnd);
  // The inferred string and an intact direct chain can overlap across a
  // real command boundary. A jump in the direct chain cannot be judged
  // using the original malformed opcode or the edited string's length.
  // Keep this special recovery local to an already identified partial
  // opcode boundary. The plausible lexical chain is independent of the
  // document encoding; only concrete address verification needs UTF-8.
  const insertion = prefix && prefix.length < 3 &&
    '010'.startsWith(prefix) && insertedPrefix(syntax, offset) !== undefined;
  const partialString = command?.inferredStringEnd !== undefined &&
    command.hasSeparator && command.opcodeEnd - start < 3;
  const directStart = insertion ? offset : partialString ? command.opcodeEnd + 3 : undefined;
  const plausibleDirect = directStart !== undefined && syntax.lookahead.crossesInvalidString(directStart);
  const uncertainDirect = directStart !== undefined && syntax.lookahead.unverifiedSuccessor(
    directStart, syntax.lookahead.stringEnd(directStart));
  const recoveries = missingStringRecoveries(syntax, range, command, offset);
  const primaryRecovery = recoveries.find((recovery) => !recovery.alternative);
  const numerics = numberRecoveries(syntax, command);
  const numeric = numerics.find((recovery) => !recovery.alternative);
  const numericAlternative = numerics.find((recovery) => recovery.alternative);
  // Distinct interpretations can result in the very same conversion. Expose
  // the edit once, with the default candidate taking priority.
  function sameEdit(previous: CompletionEdit, edit: CompletionEdit): boolean {
    return previous.instruction[0] === edit.instruction[0] && previous.start === edit.start &&
      previous.end === edit.end && previous.text === edit.text && previous.snippet === edit.snippet;
  }
  function add(edit: CompletionEdit): void {
    if (!edits.some((previous) => sameEdit(previous, edit))) edits.push(edit);
  }
  function addUnverified(edit: CompletionEdit): void {
    const index = edits.findIndex((previous) => sameEdit(previous, edit));
    if (index >= 0) {
      // A fallback can already offer the same textual edit. Its old label
      // must not imply stronger verification than the concrete check.
      edits[index] = { ...edits[index]!, preservesSuccessor: true, unverified: true };
    } else {
      add({ ...edit, alternative: true, preservesSuccessor: true, unverified: true });
    }
  }
  for (const instruction of instructions) {
    const [opcode, , , operand] = instruction;
    if (!opcode.startsWith(prefix)) continue;
    const snippet = { instruction, start, end, text: instructionSnippet(instruction), snippet: true };
    const firstEdit = edits.length;
    let unverifiedDirect: CompletionEdit[] = [];
    if (plausibleDirect && directStart !== undefined) {
      const candidates: CompletionEdit[] = [{ ...snippet, end: directStart, preservesSuccessor: true }];
      if (opcode === '010' && partialString && command) {
        // A single separator may instead terminate an empty literal.
        candidates.push({ instruction, start, end: command.opcodeEnd, text: opcode + '200',
          snippet: false, restoresMissingSeparator: true, preservesSuccessor: true });
      }
      const verified = candidates.filter((edit) => {
        if (encoding !== 'utf8') return false;
        const text = edit.snippet ? edit.text.replace(/\$\{1:(\d+)\}/g, '$1').replace(/\$0/g, '') : edit.text;
        return validUtf8CommandStream(syntax.source.slice(0, edit.start) + text + syntax.source.slice(edit.end));
      });
      unverifiedDirect = candidates.filter((edit) => !verified.includes(edit));
      if (verified.length) {
        for (const [i, edit] of verified.entries()) add(i === 0 ? edit : { ...edit, alternative: true });
        for (const edit of unverifiedDirect) addUnverified(edit);
        continue;
      }
    }
    const unverified = command?.unverifiedSuccessorStart;
    // Use the inferred argument of this exact command, rather than matching
    // a particular textual prefix. Both 0 and 01 can restore PRINT_STRING.
    if (numericAlternative && operand !== 'number') {
      // Prefer keeping a plausible intact successor when discarding the
      // numeric operand. The other interpretation is explicitly destructive.
      add(repairedNumberEdit(instruction, start, { ...numericAlternative, alternative: false }));
      add({ ...snippet, alternative: true, replacesInferredOperand: true });
    } else if (numeric) {
      add(repairedNumberEdit(instruction, start, numeric));
    } else if (primaryRecovery) {
      if (opcode === '010') {
        add({ instruction, start, end: primaryRecovery.operandStart, text: opcode + '200', snippet: false,
          restoresMissingSeparator: true });
        if (primaryRecovery.replacementEnd < primaryRecovery.literalEnd) {
          add({ ...snippet, end: primaryRecovery.replacementEnd, alternative: true });
        }
        // A real separator may also precede an unfinished 010 operand.
        // Keep the template choice, but never use the greedy malformed range
        // to replace any bytes after the recovered literal.
        if (command?.hasSeparator && !command.complete &&
            syntax.source.slice(start, command.opcodeEnd) === '010') {
          add({ ...snippet, end: primaryRecovery.literalEnd, alternative: true, replacesInferredOperand: true });
        }
      } else {
        add({ ...snippet, end: primaryRecovery.replacementEnd,
          ...(primaryRecovery.unverifiedSuccessorStart !== undefined ? { replacesInferredOperand: true } : {}) });
      }
      if (primaryRecovery.unverifiedSuccessorStart !== undefined) {
        addUnverified({ ...snippet, end: primaryRecovery.unverifiedSuccessorStart });
      }
    } else if (opcode === '010' && command?.inferredStringEnd !== undefined) {
      const separator = syntax.source.startsWith('200', command.opcodeEnd) ? '' : '200';
      add({ instruction, start, end: command.opcodeEnd, text: opcode + separator, snippet: false });
      if (end < command.inferredStringEnd) add({ ...snippet, alternative: true });
    } else if (tail && tail.operand === operand) {
      // PUSH accepts arbitrary precision, but STORE/LOAD are bounded by the
      // native variable-ID rules. Preserve the original digits and select
      // them for correction rather than silently introducing an invalid ID.
      const valueStart = opcodeEnd + (tail.needsSeparator ? 0 : 3) + 3;
      if ((opcode === '510' || opcode === '511') &&
          !safeNumber(syntax.source, opcode, valueStart, end - 3)) {
        const value = syntax.source.slice(valueStart, end - 3);
        add({ ...snippet, text: opcode + '200990${1:' + value + '}200$0', requiresOperandEdit: true });
      } else {
        add({ instruction, start, end: opcodeEnd, text: tail.needsSeparator ? opcode + '200' : opcode, snippet: false });
      }
    } else {
      add(unverified === undefined ? snippet : { ...snippet, replacesInferredOperand: true });
    }
    if (numericAlternative && operand === 'number') add(repairedNumberEdit(instruction, start, numericAlternative));
    for (const recovery of recoveries) {
      if (!recovery.alternative) continue;
      if (opcode === '010') {
        add({ instruction, start, end: recovery.operandStart, text: opcode + '200', snippet: false,
          alternative: true, restoresMissingSeparator: true });
      } else {
        // A separately offered literal interpretation explicitly replaces
        // the argument, while retaining the exact established continuation.
        add({ ...snippet, end: recovery.literalEnd, alternative: true, replacesInferredOperand: true });
      }
    }
    if (unverified !== undefined) {
      addUnverified({ ...snippet, end: unverified });
    }
    // A single 200 after a partial 010 can also be the terminator of an
    // empty string with its opening separator missing. Keep the ordinary
    // template first and offer this non-destructive interpretation separately.
    if (opcode === '010' && command && command.hasSeparator && command.opcodeEnd - command.start < 3) {
      const operandStart = command.opcodeEnd + 3;
      const text = '010200';
      const incomplete = !command.complete && command.end === operandStart;
      const exact = command.inferredStringEnd !== undefined &&
        syntax.lookahead.reachesExactBoundary(operandStart, command.inferredStringEnd);
      const empty = { instruction, start, end: command.opcodeEnd, text, snippet: false,
        alternative: true, restoresMissingSeparator: true };
      if (incomplete && syntax.lookahead.safeTerminal(operandStart) === syntax.source.length) {
        add(empty);
      } else if ((incomplete || exact) && syntax.lookahead.hasEstablishedContinuation(operandStart)) {
        if (encoding === 'utf8' &&
            validUtf8CommandStream(syntax.source.slice(0, start) + text + syntax.source.slice(command.opcodeEnd))) add(empty);
        else addUnverified(empty);
      }
    }
    if (uncertainDirect && directStart !== undefined) {
      // Some recoveries intentionally reject the inferred literal if its
      // continuation is broken. Keep the direct edit, but do not give that
      // locally plausible interpretation a verified-syntax label.
      addUnverified({ ...snippet, end: directStart });
    }
    if (unverifiedDirect.length && directStart !== undefined) {
      // Keep the conservative literal replacement separate and identified.
      // The raw command chain can still be preserved for manual validation
      // when its actual addresses cannot be proven (encoding or other errors).
      for (let i = firstEdit; i < edits.length; i++) {
        const edit = edits[i]!;
        if (edit.end > directStart) edits[i] = { ...edit, replacesInferredOperand: true,
          preservesSuccessor: false, unverified: false };
      }
      for (const edit of unverifiedDirect) addUnverified(edit);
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
