'use strict';

const assert = require('node:assert/strict');
const { readFile, writeFile } = require('node:fs/promises');
const { join } = require('node:path');
const { setTimeout: delay } = require('node:timers/promises');
const vscode = require('vscode');

async function waitForDiagnostic(document, code) {
  const deadline = Date.now() + 8000;
  do {
    const diagnostic = vscode.languages.getDiagnostics(document.uri).find((item) => item.code === code);
    if (diagnostic) return diagnostic;
    await delay(50);
  } while (Date.now() < deadline);
  assert.fail('Missing ' + code + ' in ' + JSON.stringify(vscode.languages.getDiagnostics(document.uri)));
}

async function run() {
  const extension = vscode.extensions.getExtension('saku0512.charless');
  assert.equal(extension.extensionPath, process.env.CHARLESS_TEST_EXTENSION);
  await extension.activate();
  const config = vscode.workspace.getConfiguration('charless');
  await config.update('cli.path', process.env.CHARLESS_TEST_CLI, vscode.ConfigurationTarget.Global);
  const uri = vscode.Uri.joinPath(vscode.workspace.workspaceFolders[0].uri, 'sample.63');
  const original = await readFile(uri.fsPath, 'utf8');
  const document = await vscode.workspace.openTextDocument(uri);
  const editor = await vscode.window.showTextDocument(document);
  assert.equal(document.languageId, 'charless');

  const legend = await vscode.commands.executeCommand('vscode.provideDocumentSemanticTokensLegend', uri);
  const semantic = await vscode.commands.executeCommand('vscode.provideDocumentSemanticTokens', uri);
  const types = new Set();
  for (let index = 3; index < semantic.data.length; index += 5) types.add(legend.tokenTypes[semantic.data[index]]);
  assert.deepEqual([...types].sort(), ['comment', 'keyword', 'macro', 'number', 'operator', 'string']);

  async function replace(text, eol = vscode.EndOfLine.LF) {
    assert(await editor.edit((edit) => {
      edit.replace(new vscode.Range(new vscode.Position(0, 0), document.positionAt(document.getText().length)), text);
      edit.setEndOfLine(eol);
    }));
  }

  const prefix = '900200 日本語🐈\r\n210200';
  await replace(prefix + '999200', vscode.EndOfLine.CRLF);
  assert.equal(document.getText(), prefix + '999200');
  const diagnostic = await waitForDiagnostic(document, '4000999' + (Buffer.byteLength(prefix) + 1));
  assert.equal(diagnostic.message, '未定義の命令');
  assert.equal(diagnostic.source, 'Charless');
  assert(diagnostic.range.isEqual(new vscode.Range(1, 6, 1, 9)));
  assert.equal(document.isDirty, true);
  assert.equal(await readFile(uri.fsPath, 'utf8'), original);

  const unfinished = prefix + '500';
  const diagnosticsDuringEdit = [];
  const listener = vscode.languages.onDidChangeDiagnostics(({ uris }) => {
    if (uris.some((changed) => changed.toString() === uri.toString())) {
      diagnosticsDuringEdit.push(vscode.languages.getDiagnostics(uri).length);
    }
  });
  try {
    await replace(unfinished, vscode.EndOfLine.CRLF);
    const eof = await waitForDiagnostic(document, '3200500' + (Buffer.byteLength(unfinished) + 1));
    assert(eof.range.isEqual(new vscode.Range(1, 9, 1, 9)));
    assert(diagnosticsDuringEdit.every((count) => count === 1), 'diagnostic disappeared before its replacement');
  } finally {
    listener.dispose();
  }
  assert(await editor.edit((edit) => edit.setEndOfLine(vscode.EndOfLine.LF)));
  assert.equal(document.getText(), unfinished.replace('\r\n', '\n'));
  const lfEof = await waitForDiagnostic(document, '3200500' + Buffer.byteLength(unfinished));
  assert(lfEof.range.isEqual(new vscode.Range(1, 9, 1, 9)));
  await replace(prefix + '020200', vscode.EndOfLine.CRLF);
  await delay(600);
  assert.equal(vscode.languages.getDiagnostics(uri).length, 0);

  await config.update('cli.path', join(uri.fsPath, 'missing'), vscode.ConfigurationTarget.Global);
  await replace('02020050');
  const suggestions = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri,
    new vscode.Position(0, 8));
  const push = suggestions.items.find((item) => item.label.label === '500');
  assert.equal(push.detail, '指定した非負整数をスタックに積む');
  assert.equal(push.insertText.value, '500200990${1:1}200$0');
  assert(push.range.isEqual(new vscode.Range(0, 6, 0, 8)));
  assert(await editor.insertSnippet(push.insertText, push.range));
  assert.equal(document.getText(), '0202005002009901200');
  assert.equal(document.getText(editor.selection), '1');

  await replace('02020050020099017200020200');
  const existing = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri,
    new vscode.Position(0, 7));
  const store = existing.items.find((item) => item.label.label === '510');
  assert.equal(store.insertText, '510');
  assert(store.range.isEqual(new vscode.Range(0, 6, 0, 9)));

  async function complete(text, column = text.length) {
    await replace(text);
    const list = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri,
      new vscode.Position(0, column));
    return list?.items ?? [];
  }
  const newline = await complete('21');
  assert.deepEqual(newline.map((item) => item.label.label), ['210']);
  assert.equal(newline[0].filterText, '210');
  for (const text of ['PUSH', '加算', 'PUSH50']) assert.deepEqual(await complete(text), []);
  const beforeComment = await complete('020200901200 コメント 901200', 6);
  const append = beforeComment.find((item) => item.label.label === '210');
  assert(append.range.isEqual(new vscode.Range(0, 6, 0, 6)));
  const typedBeforeComment = await complete('21900200 コメント', 2);
  assert.deepEqual(typedBeforeComment.map((item) => item.label.label), ['210']);
  assert(typedBeforeComment[0].range.isEqual(new vscode.Range(0, 0, 0, 2)));
  await delay(600);
  assert.equal(vscode.languages.getDiagnostics(uri).length, 0);

  if (process.platform !== 'win32') {
    const workspace = vscode.workspace.workspaceFolders[0].uri.fsPath;
    const fixture = join(workspace, 'fixture-cli');
    const callsFile = join(workspace, 'calls.log');
    const diagnosticFile = join(workspace, 'fixture-diagnostic');
    await writeFile(fixture, [
      '#!/usr/bin/env node',
      'const fs = require("node:fs");',
      `fs.appendFileSync(${JSON.stringify(callsFile)}, "x");`,
      `console.error(fs.readFileSync(${JSON.stringify(diagnosticFile)}, "utf8"));`,
      'process.exitCode = 1;',
      '',
    ].join('\n'), { mode: 0o700 });

    await replace('999200');
    await writeFile(diagnosticFile, '40009991');
    await config.update('cli.path', fixture, vscode.ConfigurationTarget.Global);
    await waitForDiagnostic(document, '40009991');
    const callsBeforeSave = await readFile(callsFile, 'utf8');
    const versionBeforeSave = document.version;
    assert(await document.save());
    assert.equal(document.version, versionBeforeSave);
    await delay(700);
    assert.equal(await readFile(callsFile, 'utf8'), callsBeforeSave);
    assert.equal(vscode.languages.getDiagnostics(uri)[0]?.code, '40009991');

    await writeFile(diagnosticFile, '10020000');
    await replace('020200');
    const deadline = Date.now() + 8000;
    while (vscode.languages.getDiagnostics(uri).length !== 0 && Date.now() < deadline) await delay(50);
    assert.equal(await readFile(callsFile, 'utf8'), callsBeforeSave + 'x');
    assert.equal(vscode.languages.getDiagnostics(uri).length, 0);
  }

  console.log('Installed Charless VSIX passed language registration, colors, completion and dirty-buffer diagnostics.');
}

module.exports = { run };
