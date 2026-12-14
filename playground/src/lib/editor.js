import { EditorState, RangeSetBuilder, StateEffect, StateField } from '@codemirror/state';
import {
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
function highlight(doc) {
  const source = doc.toString();
  const ranges = new RangeSetBuilder();
  let i = 0;
  function mark(end, kind) {
    end = Math.min(source.length, end);
    if (end > i) ranges.add(i, end, Decoration.mark({ class: 'syntax-' + kind }));
    i = end;
  }
  function take(token, kind) {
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

const syntax = StateField.define({
  create: (state) => highlight(state.doc),
  update: (value, tr) => (tr.docChanged ? highlight(tr.newDoc) : value),
  provide: (field) => EditorView.decorations.from(field),
});
const showError = StateEffect.define();
const errors = StateField.define({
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

// Preserve original line endings, including mixed CRLF/LF files. Only
// newly inserted lines use the first line ending of the original file.
function applyEdits(raw, update, eol) {
  const starts = [0];
  for (const match of raw.matchAll(/\r\n?|\n/g)) starts.push(match.index + match[0].length);
  const rawIndex = (pos) => {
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

export function createEditor(parent, source, changed, cursor) {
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
        EditorView.lineWrapping,
        EditorView.contentAttributes.of({
          'aria-label': 'ソースコード',
          spellcheck: 'false',
          autocapitalize: 'off',
          autocorrect: 'off',
        }),
        keymap.of([...defaultKeymap, ...historyKeymap]),
        EditorView.updateListener.of((update) => {
          if (update.docChanged) {
            source = applyEdits(source, update, eol);
            changed(source);
          }
          if (update.selectionSet || update.docChanged) {
            const pos = update.state.selection.main.head;
            const line = update.state.doc.lineAt(pos);
            cursor(line.number, pos - line.from + 1);
          }
        }),
      ],
    }),
  });
  return {
    destroy: () => view.destroy(),
    highlight(offset) {
      const effects = [showError.of(offset)];
      if (offset != null) effects.push(EditorView.scrollIntoView(offset, { y: 'center' }));
      view.dispatch({ effects });
    },
    jump(offset) {
      view.dispatch({ selection: { anchor: offset }, scrollIntoView: true });
      view.focus();
    },
  };
}
