import assert from 'node:assert/strict';
import Module from 'node:module';
import { test } from 'node:test';
import type * as vscode from 'vscode';

// Run the actual completion provider without requiring a graphical Electron
// host. Only VS Code's registration and value-object APIs are stubbed.
test('局所的な後続命令の保持と引数置換を補完UIで区別する', (t) => {
  let provider: vscode.CompletionItemProvider | undefined;
  const noop = () => ({ dispose() {} });
  class Range {
    constructor(readonly start: number, readonly end: number) {}
  }
  class SnippetString {
    constructor(readonly value: string) {}
  }
  class CompletionItem {
    constructor(readonly label: vscode.CompletionItemLabel) {}
  }
  class CompletionList {
    constructor(readonly items: vscode.CompletionItem[], readonly isIncomplete: boolean) {}
  }
  const host = {
    SemanticTokensLegend: class {},
    CompletionItemKind: { Keyword: 13 },
    CompletionItem, CompletionList, Range, SnippetString,
    LanguageStatusSeverity: { Information: 0 },
    languages: {
      registerDocumentSemanticTokensProvider: noop,
      registerCompletionItemProvider: (_language: string, registered: vscode.CompletionItemProvider) => {
        provider = registered;
        return noop();
      },
      createDiagnosticCollection: noop,
      createLanguageStatusItem: noop,
    },
    workspace: {
      isTrusted: false, textDocuments: [],
      onDidOpenTextDocument: noop, onDidChangeTextDocument: noop, onDidCloseTextDocument: noop,
      onDidChangeConfiguration: noop, onDidGrantWorkspaceTrust: noop,
    },
    window: { activeTextEditor: undefined, onDidChangeActiveTextEditor: noop },
  };
  const loader = Module as unknown as { _load: (request: string, ...args: unknown[]) => unknown };
  const original = loader._load;
  let extension: typeof import('../src/extension');
  try {
    loader._load = function (request, ...args) {
      return request === 'vscode' ? host : original.call(this, request, ...args);
    };
    extension = require('../src/extension') as typeof import('../src/extension');
  } finally {
    loader._load = original;
  }
  const context = { subscriptions: [] as Array<{ dispose(): void }> };
  extension.activate(context as unknown as vscode.ExtensionContext);
  t.after(() => context.subscriptions.forEach((subscription) => subscription.dispose()));
  assert(provider);

  for (const prefix of ['0', '0200']) {
    for (const suffix of ['8032009012009012007002009906200', '804200901200 900200 x 000901200']) {
      for (const encoding of ['utf8', 'shiftjis']) {
        const text = prefix + suffix + '\n999200';
        const document = {
          encoding, version: 1, getText: () => text,
          offsetAt: () => 1, positionAt: (offset: number) => offset,
        };
        const list = provider.provideCompletionItems(document as unknown as vscode.TextDocument,
          {} as vscode.Position, {} as vscode.CancellationToken, {} as vscode.CompletionContext);
        assert(list instanceof CompletionList);
        const replacement = list.items.find((item) => item.sortText === '0200');
        assert(replacement && typeof replacement.label !== 'string');
        assert.match(replacement.label.detail ?? '', /既存引数を置換/);
        const preservation: vscode.CompletionItem | undefined = list.items.find((item) => item.sortText === '0201');
        assert(preservation && typeof preservation.label !== 'string');
        assert.match(preservation.label.detail ?? '', /後続入力を保持・構文未検証/);
        assert(preservation.range instanceof Range && preservation.insertText instanceof SnippetString);
        assert.deepEqual(preservation.range, new Range(0, prefix.length));
        assert.equal(text.slice(0, preservation.range.start) + preservation.insertText.value +
          text.slice(preservation.range.end), '020200' + suffix + '\n999200');
      }
    }
  }
  for (const [stem, caret, suffix] of [
    ['502009901', 2, '600200'],
    ['59900', 1, '000'],
  ] as const) {
    const text = stem + suffix + '\n999200';
    const document = {
      encoding: 'utf8', version: 1, getText: () => text,
      offsetAt: () => caret, positionAt: (offset: number) => offset,
    };
    const list = provider.provideCompletionItems(document as unknown as vscode.TextDocument,
      {} as vscode.Position, {} as vscode.CancellationToken, {} as vscode.CompletionContext);
    assert(list instanceof CompletionList);
    const preservation: vscode.CompletionItem | undefined = list.items.find((item) => item.sortText === '5010');
    assert(preservation && typeof preservation.label !== 'string');
    assert.match(preservation.label.detail ?? '', /後続入力を保持・構文未検証/);
    assert(preservation.range instanceof Range && preservation.insertText instanceof SnippetString);
    assert.deepEqual(preservation.range, new Range(0, stem.length));
    assert.equal(preservation.insertText.value + text.slice(preservation.range.end), '501200' + suffix + '\n999200');
    const replacement: vscode.CompletionItem | undefined = list.items.find((item) => item.sortText === '5011');
    assert(replacement && typeof replacement.label !== 'string');
    assert.match(replacement.label.detail ?? '', /既存引数を置換/);
    assert.doesNotMatch(replacement.label.detail ?? '', /後続入力を保持/);
    const greedyNumber: vscode.CompletionItem | undefined = list.items.find((item) => item.sortText === '5000');
    assert(greedyNumber && typeof greedyNumber.label !== 'string');
    assert.doesNotMatch(greedyNumber.label.detail ?? '', /後続入力を保持/);
    const repairedNumber: vscode.CompletionItem | undefined = list.items.find((item) => item.sortText === '5001');
    assert(repairedNumber && typeof repairedNumber.label !== 'string');
    assert.match(repairedNumber.label.detail ?? '', /後続入力を保持・構文未検証/);
  }
});
