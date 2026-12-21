import assert from 'node:assert/strict';
import { readFile, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import * as vscode from 'vscode';

async function waitForDiagnostic(document: vscode.TextDocument, code: string): Promise<vscode.Diagnostic> {
  const deadline = Date.now() + 8000;
  do {
    const diagnostic = vscode.languages.getDiagnostics(document.uri).find((item) => item.code === code);
    if (diagnostic) return diagnostic;
    await delay(50);
  } while (Date.now() < deadline);
  assert.fail('Missing ' + code + ' in ' + JSON.stringify(vscode.languages.getDiagnostics(document.uri)));
}

function completionLabel({ label }: vscode.CompletionItem): string {
  return typeof label === 'string' ? label : label.label;
}

export async function run(): Promise<void> {
  const extension = vscode.extensions.getExtension<unknown>('saku0512.charless');
  assert(extension, 'Charless was not loaded from the VSIX');
  assert.equal(extension.extensionPath, process.env['CHARLESS_TEST_EXTENSION']);
  await extension.activate();
  const config = vscode.workspace.getConfiguration('charless');
  const cli = process.env['CHARLESS_TEST_CLI'];
  assert(cli, 'Missing test CLI path');
  await config.update('cli.path', cli, vscode.ConfigurationTarget.Global);
  const folder = vscode.workspace.workspaceFolders?.[0];
  assert(folder, 'Missing test workspace');
  const uri = vscode.Uri.joinPath(folder.uri, 'sample.63');
  const original = await readFile(uri.fsPath, 'utf8');
  const document = await vscode.workspace.openTextDocument(uri);
  const editor = await vscode.window.showTextDocument(document);
  assert.equal(document.languageId, 'charless');

  const legend = await vscode.commands.executeCommand<vscode.SemanticTokensLegend>(
    'vscode.provideDocumentSemanticTokensLegend', uri);
  const semantic = await vscode.commands.executeCommand<vscode.SemanticTokens>(
    'vscode.provideDocumentSemanticTokens', uri);
  assert(legend && semantic, 'Missing semantic tokens');
  const types = new Set<string>();
  for (let index = 3; index < semantic.data.length; index += 5) {
    const typeIndex = semantic.data[index];
    assert(typeIndex !== undefined, 'Missing token type index');
    const type = legend.tokenTypes[typeIndex];
    assert(type !== undefined, 'Unknown token type index');
    types.add(type);
  }
  assert.deepEqual([...types].sort(), ['comment', 'keyword', 'macro', 'number', 'operator', 'string']);

  async function replace(text: string, eol = vscode.EndOfLine.LF): Promise<void> {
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
  const diagnosticsDuringEdit: number[] = [];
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
  async function complete(text: string, column = text.length): Promise<vscode.CompletionList> {
    await replace(text);
    const list = await vscode.commands.executeCommand<vscode.CompletionList>(
      'vscode.executeCompletionItemProvider', uri, new vscode.Position(0, column));
    return list ?? new vscode.CompletionList();
  }
  const suggestions = await complete('02020050');
  assert.equal(suggestions.isIncomplete, true);
  const push = suggestions.items.find((item) => completionLabel(item) === '500');
  assert(push?.insertText instanceof vscode.SnippetString);
  assert(push.range instanceof vscode.Range);
  assert.equal(push.detail, '指定した非負整数をスタックに積む');
  assert.equal(push.insertText.value, '500200990${1:1}200$0');
  assert(push.range.isEqual(new vscode.Range(0, 6, 0, 8)));
  assert(await editor.insertSnippet(push.insertText, push.range));
  assert.equal(document.getText(), '0202005002009901200');
  assert.equal(document.getText(editor.selection), '1');

  const existing = await complete('02020050020099017200020200', 7);
  const store = existing.items.find((item) => completionLabel(item) === '510');
  assert(store?.range instanceof vscode.Range);
  assert.equal(store.insertText, '510');
  assert(store.range.isEqual(new vscode.Range(0, 6, 0, 9)));

  const newline = await complete('21');
  assert.deepEqual(newline.items.map(completionLabel), ['210']);
  assert.equal(newline.items[0]?.filterText, '210');
  const narrow = await complete('50');
  assert.equal(narrow.isIncomplete, true);
  assert.deepEqual(narrow.items.map(completionLabel), ['500', '501']);
  const expanded = await complete('5');
  assert.deepEqual(expanded.items.map(completionLabel), ['500', '501', '510', '511', '520', '521', '522', '523', '524']);
  for (const text of ['59', 'PUSH', '加算', 'PUSH50']) assert.deepEqual((await complete(text)).items, []);
  const beforeComment = await complete('020200901200 コメント 901200', 6);
  const append = beforeComment.items.find((item) => completionLabel(item) === '210');
  assert(append?.range instanceof vscode.Range);
  assert(append.range.isEqual(new vscode.Range(0, 6, 0, 6)));
  const typedBeforeComment = await complete('21900200 コメント', 2);
  assert.deepEqual(typedBeforeComment.items.map(completionLabel), ['210']);
  const typedRange = typedBeforeComment.items[0]?.range;
  assert(typedRange instanceof vscode.Range);
  assert(typedRange.isEqual(new vscode.Range(0, 0, 0, 2)));
  for (const [text, opcode, expected] of [
    ['502009901200020200', '500', '5002009901200020200'],
    ['5020099042200020200', '500', '50020099042200020200'],
    ['509901200', '500', '5002009901200'],
    ['01200297200210200', '010', '010200297200210200'],
    ['02200', '020', '020200'],
  ] as const) {
    const completions = await complete(text, 2);
    const item = completions.items.find((candidate) => completionLabel(candidate) === opcode);
    assert(item?.range instanceof vscode.Range);
    assert(item.range.isEqual(new vscode.Range(0, 0, 0, 2)));
    const { insertText, range } = item;
    assert(typeof insertText === 'string');
    assert(await editor.edit((edit) => edit.replace(range, insertText)));
    assert.equal(document.getText(), expected);
  }
  for (const [text, column, opcode, replaceEnd, expected] of [
    ['01200', 2, '010', 5, '010200297298200'],
    ['50200990', 2, '500', 8, '5002009901200'],
    ['50990', 2, '500', 5, '5002009901200'],
    ['500200990200', 3, '500', 12, '5002009901200'],
    ['012005002009901200', 1, '020', 5, '0202005002009901200'],
    ['012005002009901200', 2, '010', 5, '0102002972982005002009901200'],
    ['01200210200', 1, '020', 5, '020200210200'],
    ['01200297210200', 1, '020', 8, '020200210200'],
    ['012003210200', 1, '020', 6, '020200210200'],
  ] as const) {
    const completions = await complete(text, column);
    const item = completions.items.find((candidate) => completionLabel(candidate) === opcode);
    assert(item?.range instanceof vscode.Range);
    assert(item.range.isEqual(new vscode.Range(0, 0, 0, replaceEnd)));
    assert(item.insertText instanceof vscode.SnippetString);
    assert(await editor.insertSnippet(item.insertText, item.range));
    assert.equal(document.getText(), expected);
  }
  // Exercise the real provider and apply each completion to the editor.
  for (const [text, column, restored] of [
    ['0120040001200', 2, '01020040001200'],
    ['012003210200', 2, '0102003210200'],
    ['01200210200', 2, '010200210200'],
  ] as const) {
    const items = (await complete(text, column)).items.filter((item) => completionLabel(item) === '010');
    const primary = items.find((item) => item.sortText === '0100');
    assert(primary?.range instanceof vscode.Range);
    assert.equal(primary.insertText, '010');
    assert(primary.range.isEqual(new vscode.Range(0, 0, 0, 2)));
    assert(await editor.edit((edit) => edit.replace(primary.range as vscode.Range, '010')));
    assert.equal(document.getText(), restored);
    if (text === '0120040001200') {
      assert.equal(items.length, 1);
    } else {
      assert.equal(items.length, 2);
      const alternatives = (await complete(text, column)).items;
      const alternative = alternatives.find((item) => item.sortText === '0101');
      assert(alternative && typeof alternative.label !== 'string');
      assert(alternative.label.detail?.includes('後続命令を保持'));
      assert(alternative.range instanceof vscode.Range && alternative.insertText instanceof vscode.SnippetString);
      assert(await editor.insertSnippet(alternative.insertText, alternative.range));
      assert.equal(document.getText(), '010200297298200210200');
    }
  }
  for (const [text, column, opcode, expected] of [
    ['5210200', 1, '500', '5002009901200210200'],
    ['5020200', 1, '500', '5002009901200020200'],
    ['2000200', 1, '210', '210200000200'],
    ['50210200', 2, '500', '5002009901200210200'],
    ['0202005210200', 7, '500', '0202005002009901200210200'],
  ] as const) {
    const item = (await complete(text, column)).items.find((candidate) => completionLabel(candidate) === opcode);
    assert(item?.range instanceof vscode.Range && item.insertText instanceof vscode.SnippetString);
    assert.equal(item.range.end.character, column);
    assert(await editor.insertSnippet(item.insertText, item.range));
    assert.equal(document.getText(), expected);
  }
  // Restore a one-digit prefix, and ensure alternatives cannot break a successor.
  for (const [text, column, opcode, result] of [
    ['0200297298200', 1, '010', '010200297298200'],
    ['0200200', 1, '010', '010200200'],
    ['0120010200020200', 1, '020', '020200020200'],
    ['0002000200', 4, '210', '000210200000200'],
  ] as const) {
    const list = await complete(text, column);
    const item = list.items.find((candidate) => candidate.sortText === opcode + '0');
    assert(item?.range instanceof vscode.Range && item.insertText);
    const insertion = item.insertText;
    const range = item.range;
    if (insertion instanceof vscode.SnippetString) {
      assert(await editor.insertSnippet(insertion, range));
    } else {
      assert(await editor.edit((edit) => edit.replace(range, insertion)));
    }
    assert.equal(document.getText(), result);
    if (text === '0120010200020200') {
      assert(!list.items.some((candidate) => candidate.sortText === '0101'));
    }
  }
  // Apply the four review regressions through the installed provider.
  for (const [text, column, opcode, result] of [
    ['012006900200200020200', 1, '020', '020200020200'],
    ['012009510200990256200', 1, '020', '020200'],
    ['012009511200990256200', 1, '020', '020200'],
    ['012009700200990256200', 1, '020', '020200'],
    ['010297298200020200', 3, '010', '010200297298200020200'],
    ['01297298200', 2, '010', '010200297298200'],
    ['0297298200', 1, '010', '010200297298200'],
  ] as const) {
    const list = await complete(text, column);
    const primary = list.items.find((candidate) => candidate.sortText === opcode + '0');
    assert(primary?.range instanceof vscode.Range && primary.insertText);
    const insertion = primary.insertText;
    const range = primary.range;
    if (insertion instanceof vscode.SnippetString) assert(await editor.insertSnippet(insertion, range));
    else assert(await editor.edit((edit) => edit.replace(range, insertion)));
    assert.equal(document.getText(), result);
    assert(!list.items.some((candidate) => candidate.sortText === '0101'));
  }
  const ambiguousSeparator = await complete('01210200', 2);
  const restoreSeparator = ambiguousSeparator.items.find((item) => item.sortText === '0101');
  assert(restoreSeparator && typeof restoreSeparator.label !== 'string');
  assert(restoreSeparator.label.detail?.includes('区切りを補う'));
  assert(restoreSeparator.range instanceof vscode.Range && typeof restoreSeparator.insertText === 'string');
  const restoredRange = restoreSeparator.range, restoredText = restoreSeparator.insertText;
  assert(await editor.edit((edit) => edit.replace(restoredRange, restoredText)));
  assert.equal(document.getText(), '010200210200');
  // A recovered complete opcode is not proof that the prior digits were
  // part of the opcode rather than a NUL character in the literal.
  const nulCollision = await complete('010297200', 1);
  const nulItems = nulCollision.items.filter((item) => completionLabel(item) === '010');
  assert.equal(nulItems.length, 2);
  const nulPreservation = nulItems.find((item) => item.sortText === '0101');
  assert(nulPreservation && typeof nulPreservation.label !== 'string');
  assert(nulPreservation.label.detail?.includes('既存引数を保持'));
  assert(nulPreservation.range instanceof vscode.Range && typeof nulPreservation.insertText === 'string');
  const nulRange = nulPreservation.range, nulText = nulPreservation.insertText;
  assert.equal(nulRange.end.character, 1);
  assert(await editor.edit((edit) => edit.replace(nulRange, nulText)));
  assert.equal(document.getText(), '01020010297200');

  const threeInterpretations = (await complete('010210200', 1)).items.filter((item) => completionLabel(item) === '010');
  assert.deepEqual(threeInterpretations.map((item) => item.sortText), ['0100', '0101', '0102']);
  assert(threeInterpretations.some((item) => typeof item.label !== 'string' && item.label.detail?.includes('既存引数を保持')));

  for (const [text, column, opcode, result] of [
    ['0297298200020200', 1, '020', '020200020200'],
    ['01297298200020200', 1, '040', '040200020200'],
    ['010200900200 comment', 1, '010', '01020010200900200 comment'],
    ['09002000000200020200', 1, '020', '020200020200'],
  ] as const) {
    const primary = (await complete(text, column)).items.find((item) => item.sortText === opcode + '0');
    assert(primary?.range instanceof vscode.Range && primary.insertText);
    const range = primary.range, insertion = primary.insertText;
    if (insertion instanceof vscode.SnippetString) assert(await editor.insertSnippet(insertion, range));
    else assert(await editor.edit((edit) => edit.replace(range, insertion)));
    assert.equal(document.getText(), result);
  }
  const bounded = (await complete('500200990256200020200', 1)).items.find((item) => item.sortText === '5100');
  assert(bounded && typeof bounded.label !== 'string');
  assert(bounded.label.detail?.includes('変数 ID の修正が必要'));
  assert(bounded.range instanceof vscode.Range && bounded.insertText instanceof vscode.SnippetString);
  assert(await editor.insertSnippet(bounded.insertText, bounded.range));
  assert.equal(document.getText(), '510200990256200020200');
  assert.equal(document.getText(editor.selection), '256');
  const overlappingHalt = (await complete('0000000', 1)).items.find((item) => item.sortText === '0200');
  assert(overlappingHalt?.range instanceof vscode.Range && overlappingHalt.insertText instanceof vscode.SnippetString);
  assert(await editor.insertSnippet(overlappingHalt.insertText, overlappingHalt.range));
  assert.equal(document.getText(), '020200000000');
  const restoredLocal = (await complete('0102008052007012009900200', 1)).items.find((item) => item.sortText === '0100');
  assert(restoredLocal && typeof restoredLocal.label !== 'string');
  assert(restoredLocal.label.detail?.includes('既存引数を保持して区切りを補う'));
  assert(restoredLocal.range instanceof vscode.Range && typeof restoredLocal.insertText === 'string');
  assert(await editor.edit((edit) => edit.replace(restoredLocal.range as vscode.Range, restoredLocal.insertText as string)));
  assert.equal(document.getText(), '010200102008052007012009900200');
  const numericRecovery = (await complete('50200990151020099023200', 2)).items.find((item) => item.sortText === '5000');
  assert(numericRecovery?.range instanceof vscode.Range && typeof numericRecovery.insertText === 'string');
  assert(await editor.edit((edit) => edit.replace(numericRecovery.range as vscode.Range, numericRecovery.insertText as string)));
  assert.equal(document.getText(), '500200990120051020099023200');
  const numericConversion = (await complete('502009901900200 memo', 2)).items.find((item) => item.sortText === '5010');
  assert(numericConversion?.range instanceof vscode.Range && numericConversion.insertText instanceof vscode.SnippetString);
  assert(await editor.insertSnippet(numericConversion.insertText, numericConversion.range));
  assert.equal(document.getText(), '501200900200 memo');
  const ambiguousNumber = await complete('509901000 \n020200', 2);
  for (const [sortText, preserves] of [['5000', false], ['5001', true],
    ['5010', true], ['5011', false]] as const) {
    const item = ambiguousNumber.items.find((candidate) => candidate.sortText === sortText);
    assert(item && typeof item.label !== 'string', sortText);
    assert.equal(item.label.detail?.includes('後続命令を保持'), preserves, sortText);
  }
  const unverifiedInsertion = (await complete('0802200404200020200', 1)).items.find((item) => item.sortText === '0101');
  assert(unverifiedInsertion && typeof unverifiedInsertion.label !== 'string');
  assert(unverifiedInsertion.label.detail?.includes('構文未検証'));
  const uncertain = await complete('012005002009901200999200', 1);
  const conversion = uncertain.items.find((item) => item.sortText === '0200');
  assert(conversion && typeof conversion.label !== 'string');
  assert(conversion.label.detail?.includes('既存引数を置換'));
  const preservation = uncertain.items.find((item) => item.sortText === '0201');
  assert(preservation && typeof preservation.label !== 'string');
  assert(preservation.label.detail?.includes('構文未検証'));
  assert(preservation.range instanceof vscode.Range && preservation.insertText instanceof vscode.SnippetString);
  assert(await editor.insertSnippet(preservation.insertText, preservation.range));
  assert.equal(document.getText(), '0202005002009901200999200');
  for (const [text, column] of [['200', 1], ['990', 2], ['500200990200', 9]] as const) {
    assert.deepEqual((await complete(text, column)).items, []);
  }
  await delay(600);
  assert.equal(vscode.languages.getDiagnostics(uri).length, 0);

  if (process.platform !== 'win32') {
    const workspace = folder.uri.fsPath;
    const fixture = join(workspace, 'fixture-cli');
    const callsFile = join(workspace, 'calls.log');
    const diagnosticFile = join(workspace, 'fixture-diagnostic');
    await writeFile(fixture, [
      '#!/bin/sh',
      'fixture_dir=${0%/*}',
      'printf x >> "$fixture_dir/calls.log"',
      'cat "$fixture_dir/fixture-diagnostic" >&2',
      'exit 1',
      '',
    ].join('\n'), { mode: 0o700 });

    await replace('999200');
    await writeFile(diagnosticFile, '40009991');
    await config.update('cli.path', fixture, vscode.ConfigurationTarget.Global);
    await waitForDiagnostic(document, '40009991');
    let callsBeforeSave = await readFile(callsFile, 'utf8');
    const versionBeforeSave = document.version;
    assert(await document.save());
    assert.equal(document.version, versionBeforeSave);
    await delay(700);
    assert.equal(await readFile(callsFile, 'utf8'), callsBeforeSave);
    assert.equal(vscode.languages.getDiagnostics(uri)[0]?.code, '40009991');

    // Reopen identical ASCII contents with a different save encoding.
    // The validation cache must not key solely on text/version. Use a
    // distinct, positioned fixture diagnostic to acknowledge completion of
    // this validation; the old identical diagnostic intentionally stays
    // visible until its replacement and is not a completion barrier.
    await writeFile(diagnosticFile, '30019991');
    const reopened = await vscode.workspace.openTextDocument(uri, { encoding: 'shiftjis' });
    assert.equal(reopened, document);
    assert.equal(reopened.encoding, 'shiftjis');
    assert.equal(reopened.getText(), '999200');
    await waitForDiagnostic(document, '30019991');
    assert.equal(await readFile(callsFile, 'utf8'), callsBeforeSave + 'x');
    callsBeforeSave += 'x';

    await writeFile(diagnosticFile, '10020000');
    await replace('020200');
    const deadline = Date.now() + 8000;
    while ((vscode.languages.getDiagnostics(uri).length !== 0 ||
        (await readFile(callsFile, 'utf8')) === callsBeforeSave) && Date.now() < deadline) await delay(50);
    assert.equal(await readFile(callsFile, 'utf8'), callsBeforeSave + 'x');
    assert.equal(vscode.languages.getDiagnostics(uri).length, 0);
  }

  await config.update('cli.path', cli, vscode.ConfigurationTarget.Global);
  // Use actual files and the stable VS Code encoding API rather than a mock.
  const bomUri = vscode.Uri.joinPath(folder.uri, 'bom.63');
  const bomBytes = Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), Buffer.from('020200')]);
  await writeFile(bomUri.fsPath, bomBytes);
  const bomDocument = await vscode.workspace.openTextDocument(bomUri);
  assert.equal(bomDocument.encoding, 'utf8bom');
  assert.equal(bomDocument.getText(), '020200');
  const bomDiagnostic = await waitForDiagnostic(bomDocument, '30010001');
  assert(bomDiagnostic.range.isEqual(new vscode.Range(0, 0, 0, 1)));
  assert.deepEqual(await readFile(bomUri.fsPath), bomBytes);

  const bomEditor = await vscode.window.showTextDocument(bomDocument);
  assert(await bomEditor.edit((edit) => edit.insert(new vscode.Position(0, 6), '\0')));
  const bomNul = await waitForDiagnostic(bomDocument, '300100010');
  assert(bomNul.range.isEqual(new vscode.Range(0, 6, 0, 7)));
  assert.equal(bomDocument.isDirty, true);
  assert.deepEqual(await readFile(bomUri.fsPath), bomBytes);
  assert(await bomEditor.edit((edit) => edit.delete(new vscode.Range(0, 6, 0, 7))));
  await waitForDiagnostic(bomDocument, '30010001');

  const shiftUri = vscode.Uri.joinPath(folder.uri, 'shiftjis.63');
  const shiftPrefix = Buffer.concat([Buffer.from('900200 '), Buffer.from([0x82, 0xa0]), Buffer.from('\n')]);
  const shiftBytes = Buffer.concat([shiftPrefix, Buffer.from('70020099011200')]);
  await writeFile(shiftUri.fsPath, shiftBytes);
  const shiftDocument = await vscode.workspace.openTextDocument(shiftUri, { encoding: 'shiftjis' });
  const shiftEditor = await vscode.window.showTextDocument(shiftDocument);
  assert.equal(shiftDocument.encoding, 'shiftjis');
  assert.equal(shiftDocument.getText(), '900200 あ\n70020099011200');
  const jumpDiagnostic = await waitForDiagnostic(shiftDocument, '470070011');
  assert(jumpDiagnostic.range.isEqual(new vscode.Range(1, 0, 1, 3)));
  async function replaceShift(text: string): Promise<void> {
    assert(await shiftEditor.edit((edit) => edit.replace(
      new vscode.Range(0, 0, shiftDocument.lineCount - 1,
        shiftDocument.lineAt(shiftDocument.lineCount - 1).text.length), text)));
  }
  await replaceShift('900200 あ\0\n020200');
  const shiftNul = await waitForDiagnostic(shiftDocument, '300100010');
  assert(shiftNul.range.isEqual(new vscode.Range(0, 8, 0, 9)));
  assert.equal(shiftDocument.isDirty, true);
  assert.deepEqual(await readFile(shiftUri.fsPath), shiftBytes);
  await replaceShift('900200 🐈\0\n70020099010200');
  const warning = await waitForDiagnostic(shiftDocument, 'encoding');
  assert.equal(warning.severity, vscode.DiagnosticSeverity.Warning);
  await replaceShift('900200 あ\n70020099010200');
  const shiftDeadline = Date.now() + 8000;
  while (vscode.languages.getDiagnostics(shiftUri).length && Date.now() < shiftDeadline) await delay(50);
  assert.deepEqual(vscode.languages.getDiagnostics(shiftUri), []);
  assert.equal(shiftDocument.isDirty, true);
  assert.deepEqual(await readFile(shiftUri.fsPath), shiftBytes);
  assert(await shiftDocument.save());
  assert.deepEqual(await readFile(shiftUri.fsPath), Buffer.concat([shiftPrefix, Buffer.from('70020099010200')]));
  const closing = await vscode.workspace.openTextDocument({ language: 'charless', content: '999200' });
  await vscode.window.showTextDocument(closing);
  await waitForDiagnostic(closing, '40009991');
  await vscode.commands.executeCommand('workbench.action.revertAndCloseActiveEditor');
  const deadline = Date.now() + 8000;
  while ((!closing.isClosed || vscode.languages.getDiagnostics(closing.uri).length) && Date.now() < deadline) {
    await delay(50);
  }
  assert(closing.isClosed, 'The test document did not close');
  assert.equal(vscode.languages.getDiagnostics(closing.uri).length, 0);

  console.log('Installed Charless VSIX passed language registration, colors, completion and dirty-buffer diagnostics.');
}
