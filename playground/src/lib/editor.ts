import { type Text, EditorState, RangeSetBuilder, StateEffect, StateField } from '@codemirror/state';
import {
  type ViewUpdate,
  type DecorationSet,
  Decoration,
  EditorView,
  highlightActiveLine,
  highlightActiveLineGutter,
  keymap,
  lineNumbers,
} from '@codemirror/view';
import { defaultKeymap, history, historyKeymap } from '@codemirror/commands';

// Scan operands in context: "200" in a length-prefixed character is data.
// The shared C parser is authoritative for diagnostics and execution.
function highlight(doc: Text) {
  const source = doc.toString();
  const ranges = new RangeSetBuilder<Decoration>();
  let i = 0;
  function mark(end: number, kind: string) {
    end = Math.min(source.length, end);
    if (end > i) ranges.add(i, end, Decoration.mark({ class: 'syntax-' + kind }));
    i = end;
  }
  function take(token: string, kind: string) {
    if (!source.startsWith(token, i)) return false;
    mark(i + token.length, kind);
    return true;
  }
  while (i < source.length) {
    if (source.startsWith('900200', i) || source.startsWith('901200', i)) {
      const multi = source[i + 2] === '1';
      const end = source.indexOf(multi ? '901200' : '\n', i + 6);
      mark(end < 0 ? source.length : end + (multi ? 6 : 0), 'comment');
      continue;
    }
    const op = source.slice(i, i + 3);
    if (!/^\d{3}$/.test(op)) {
      i++;
      continue;
    }
    mark(i + 3, 'op');
    if (!take('200', 'separator')) continue;
    let end = i;
    if (op === '010') {
      while (end < source.length && !source.startsWith('200', end)) {
        if (!/[1-9]/.test(source[end])) break;
        const next = end + Number(source[end]) + 1;
        if (!/^\d+$/.test(source.slice(end + 1, next))) break;
        end = next;
      }
    } else if (['500', '510', '511', '700', '701', '702'].includes(op)) {
      if (!take('990', 'prefix')) continue;
      end = i;
      while (end < source.length && /\d/.test(source[end]) && !source.startsWith('200', end)) end++;
    } else continue;
    mark(end, 'value');
    take('200', 'separator');
  }
  return ranges.finish();
}

const syntax = StateField.define<DecorationSet>({
  create: (state) => highlight(state.doc),
  update: (value, tr) => (tr.docChanged ? highlight(tr.newDoc) : value),
  provide: (field) => EditorView.decorations.from(field),
});
const showError = StateEffect.define<number | undefined>();
const errors = StateField.define<DecorationSet>({
  create: () => Decoration.none,
  update(value, tr) {
    for (const effect of tr.effects) {
      if (!effect.is(showError)) continue;
      if (effect.value == null) return Decoration.none;
      const line = tr.newDoc.lineAt(effect.value);
      const marks = [Decoration.line({ class: 'fault-line' }).range(line.from)];
      if (effect.value < line.to) {
        marks.push(
          Decoration.mark({ class: 'fault' }).range(effect.value, Math.min(effect.value + 3, line.to)),
        );
      }
      return Decoration.set(marks, true);
    }
    return tr.docChanged ? Decoration.none : value;
  },
  provide: (field) => EditorView.decorations.from(field),
});

function debugDecorations() {
  const effect = StateEffect.define<DecorationSet>();
  const field = StateField.define<DecorationSet>({
    create: () => Decoration.none,
    update(value, tr) {
      if (tr.docChanged) return Decoration.none;
      return tr.effects.find((item) => item.is(effect))?.value ?? value;
    },
    provide: (field) => EditorView.decorations.from(field),
  });
  return { effect, field };
}

const executable = debugDecorations();
const breakpoints = debugDecorations();
const executionRange = debugDecorations();

// Convert ordered UTF-8 byte boundaries to CodeMirror offsets in one pass.
export function sourceInstructions(source: string, table: Uint32Array) {
  let byte = 1;
  let raw = 0;
  let offset = 0;
  function locate(position: number) {
    while (byte < position) {
      const cp = source.codePointAt(raw);
      if (cp === undefined) throw new RangeError('Instruction position exceeds the source');
      const width = cp > 0xffff ? 2 : 1;
      byte += cp < 0x80 ? 1 : cp < 0x800 ? 2 : width + 2;
      if (cp !== 10 || source[raw - 1] !== '\r') offset += width;
      raw += width;
    }
    return offset;
  }
  const result = [];
  for (let i = 0; i < table.length; i += 3) {
    const position = table[i];
    const end = table[i + 1];
    const opcode = table[i + 2];
    result.push({ position, end, opcode, from: locate(position), to: locate(end) });
  }
  return result;
}

export type Instruction = ReturnType<typeof sourceInstructions>[number];

export function instructionAt(instructions: Instruction[], offset: number) {
  let lo = 0;
  let hi = instructions.length;
  while (lo < hi) {
    const mid = Math.floor((lo + hi) / 2);
    if (instructions[mid].from <= offset) lo = mid + 1;
    else hi = mid;
  }
  const ins = instructions[lo - 1];
  return ins && ins.from < ins.to && offset < ins.from + 3 ? lo - 1 : -1;
}

// Preserve original line endings, including mixed CRLF/LF files. Only
// newly inserted lines use the first line ending of the original file.
function applyEdits(raw: string, update: ViewUpdate, eol: string) {
  const starts = [0];
  for (const match of raw.matchAll(/\r\n?|\n/g)) starts.push(match.index + match[0].length);
  const rawIndex = (pos: number) => {
    const line = update.startState.doc.lineAt(pos);
    return starts[line.number - 1] + pos - line.from;
  };
  let next = '',
    cursor = 0;
  update.changes.iterChanges((from, to, _a, _b, insert) => {
    next += raw.slice(cursor, rawIndex(from)) + insert.sliceString(0, insert.length, eol);
    cursor = rawIndex(to);
  });
  return next + raw.slice(cursor);
}

export function createEditor(
  parent: HTMLElement,
  source: string,
  changed: (source: string) => void,
  cursor: (line: number, column: number, offset: number) => void,
  toggleBreakpoint: (index: number) => void,
) {
  const eol = source.match(/\r\n?|\n/)?.[0] ?? '\n';
  const view = new EditorView({
    parent,
    state: EditorState.create({
      doc: source,
      extensions: [
        lineNumbers(),
        highlightActiveLine(),
        highlightActiveLineGutter(),
        history(),
        syntax,
        errors,
        executable.field,
        breakpoints.field,
        executionRange.field,
        EditorView.lineWrapping,
        EditorView.contentAttributes.of({
          'aria-label': 'ソースコード',
          spellcheck: 'false',
          autocapitalize: 'off',
          autocorrect: 'off',
        }),
        keymap.of([...defaultKeymap, ...historyKeymap]),
        EditorView.domEventHandlers({
          click(event, view) {
            if (!(event.target instanceof Element)) return;
            const target = event.target.closest<HTMLElement>('[data-debug-instruction]');
            if (target && view.state.selection.main.empty) {
              toggleBreakpoint(Number(target.dataset.debugInstruction));
            }
          },
        }),
        EditorView.updateListener.of((update) => {
          if (update.docChanged) {
            source = applyEdits(source, update, eol);
            changed(source);
          }
          if (update.selectionSet || update.docChanged) {
            const pos = update.state.selection.main.head;
            const line = update.state.doc.lineAt(pos);
            cursor(line.number, pos - line.from + 1, pos);
          }
        }),
      ],
    }),
  });
  return {
    destroy: () => view.destroy(),
    instructions(items: Instruction[]) {
      const marks = new RangeSetBuilder<Decoration>();
      for (const [index, { from, to }] of items.entries()) {
        if (from === to) continue; // implicit HALT has no source text
        marks.add(
          from,
          from + 3,
          Decoration.mark({
            class: 'debug-op',
            attributes: { 'data-debug-instruction': String(index) },
          }),
        );
      }
      view.dispatch({ effects: executable.effect.of(marks.finish()) });
    },
    breakpoints(items: Instruction[], indices: Iterable<number>) {
      const mark = Decoration.mark({ class: 'breakpoint-mark' });
      const ranges = Array.from(indices, (index) => {
        const { from } = items[index];
        return mark.range(from, from + 3);
      });
      view.dispatch({ effects: breakpoints.effect.of(Decoration.set(ranges, true)) });
    },
    execution(ins: Instruction | null) {
      const ranges =
        ins && ins.from !== ins.to
          ? [Decoration.mark({ class: 'execution-range' }).range(ins.from, ins.to)]
          : [];
      const effects: StateEffect<unknown>[] = [executionRange.effect.of(Decoration.set(ranges))];
      if (ins) effects.push(EditorView.scrollIntoView(ins.from, { y: 'nearest' }));
      view.dispatch({ effects });
    },
    highlight(offset?: number) {
      const effects: StateEffect<unknown>[] = [showError.of(offset)];
      if (offset != null) effects.push(EditorView.scrollIntoView(offset, { y: 'center' }));
      view.dispatch({ effects });
    },
    jump(offset: number) {
      view.dispatch({ selection: { anchor: offset }, scrollIntoView: true });
      view.focus();
    },
  };
}
