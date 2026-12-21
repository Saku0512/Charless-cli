import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import Module from 'node:module';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';

// The extension host owns the status UI. Stub the host API only; run the
// actual activate(), validation scheduler, encoding and subprocess handling.
test('別文書の検査が成功してもアクティブ文書の失敗状態を隠さない',
  { skip: process.platform === 'win32', timeout: 12000 }, async (t) => {
    const directory = await fs.mkdtemp(join(tmpdir(), 'charless-status-fixture-'));
    t.after(() => fs.rm(directory, { recursive: true, force: true }));
    const cli = join(directory, 'fixture-cli');
    await fs.writeFile(cli, [
      '#!/bin/sh',
      'case "$(cat "$2")" in',
      '  030200) sleep 0.7; printf "80010000\\n" >&2; exit 1;;',
      '  020200) printf "80010000\\n" >&2; exit 1;;',
      '  *) sleep 0.4; exit 0;;',
      'esac',
      '',
    ].join('\n'), { mode: 0o700 });

    const doc = (name: string, text: string) => ({
      uri: { scheme: 'untitled', toString: () => name },
      languageId: 'charless', encoding: 'utf8', version: 1, isDirty: true, isUntitled: true,
      isClosed: false, text, getText() { return this.text; },
    });
    const a = doc('untitled:a.63', '020200'), b = doc('untitled:b.63', '210200');
    type Document = typeof a;
    type TextEditor = { document: Document };
    const noop = () => ({ dispose() {} });
    const deleted = new Set<string>();
    const status = { detail: '', severity: -1, dispose() {} };
    let activeChange: ((editor: TextEditor | undefined) => void) | undefined;
    let documentChange: ((event: { document: Document }) => void) | undefined;
    let documentClose: ((document: Document) => void) | undefined;
    const host = {
      SemanticTokensLegend: class {},
      LanguageStatusSeverity: { Information: 0, Warning: 1 },
      languages: {
        registerDocumentSemanticTokensProvider: noop, registerCompletionItemProvider: noop,
        createDiagnosticCollection: () => ({
          dispose() {}, delete(uri: Document['uri']) { deleted.add(uri.toString()); },
        }),
        createLanguageStatusItem: () => status,
      },
      workspace: {
        isTrusted: true, textDocuments: [a, b],
        getConfiguration: () => ({ get: () => cli }),
        encode: (text: string) => Promise.resolve(Buffer.from(text)),
        decode: (bytes: Uint8Array) => Promise.resolve(Buffer.from(bytes).toString()),
        onDidOpenTextDocument: noop,
        onDidChangeTextDocument: (listener: typeof documentChange) => { documentChange = listener; return noop(); },
        onDidCloseTextDocument: (listener: typeof documentClose) => { documentClose = listener; return noop(); },
        onDidChangeConfiguration: noop, onDidGrantWorkspaceTrust: noop,
      },
      window: {
        activeTextEditor: { document: a } as TextEditor | undefined,
        onDidChangeActiveTextEditor: (listener: typeof activeChange) => { activeChange = listener; return noop(); },
      },
    };
    // Load the compiled extension through Node's CJS loader, substituting
    // only VS Code's unavailable module. Restore the loader immediately.
    const loader = Module as unknown as {
      _load: (request: string, ...args: unknown[]) => unknown;
    };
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
    extension.activate(context as unknown as import('vscode').ExtensionContext);
    t.after(() => context.subscriptions.forEach((subscription) => subscription.dispose()));

    async function waitForDeleted(...documents: Document[]) {
      const deadline = Date.now() + 4000;
      while (!documents.every((d) => deleted.has(d.uri.toString())) && Date.now() < deadline) await delay(20);
      assert(documents.every((d) => deleted.has(d.uri.toString())), 'The CLI validations did not finish');
    }
    await waitForDeleted(a, b);
    assert.equal(status.severity, 1);
    assert.match(status.detail, /80010000/);

    function select(document: Document) {
      host.window.activeTextEditor = { document };
      activeChange?.(host.window.activeTextEditor);
    }
    select(b);
    assert.equal(status.severity, 0);
    select(a);
    assert.equal(status.severity, 1);
    assert.match(status.detail, /80010000/);

    // Reverse the completion order: background A now fails after B succeeds.
    deleted.clear();
    select(b);
    a.text = '030200';
    a.version++;
    b.version++;
    documentChange?.({ document: a });
    documentChange?.({ document: b });
    await waitForDeleted(a, b);
    assert.equal(status.severity, 0);
    select(a);
    assert.equal(status.severity, 1);
    assert.match(status.detail, /80010000/);

    // A later successful check on A itself is allowed to clear A's warning.
    deleted.delete(a.uri.toString());
    a.text = '000200';
    a.version++;
    documentChange?.({ document: a });
    await waitForDeleted(a);
    assert.equal(status.severity, 0);
    a.isClosed = true;
    documentClose?.(a);
    select(b);
    assert.equal(status.severity, 0);
  });
