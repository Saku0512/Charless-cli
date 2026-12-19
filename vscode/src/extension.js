'use strict';

const vscode = require('vscode');
const { checkSource, diagnosticOffsets } = require('./check');
const { completionRange, instructionSnippet, instructions, scan } = require('./language');

const language = 'charless';
const tokenTypes = ['keyword', 'operator', 'macro', 'number', 'string', 'comment'];
const legend = new vscode.SemanticTokensLegend(tokenTypes);

function activate(context) {
  const documents = new WeakMap();
  function scanned(document) {
    let cached = documents.get(document);
    if (cached?.version !== document.version) {
      cached = { version: document.version, ...scan(document.getText()) };
      documents.set(document, cached);
    }
    return cached;
  }

  context.subscriptions.push(
    vscode.languages.registerDocumentSemanticTokensProvider(language, {
      provideDocumentSemanticTokens(document) {
        const builder = new vscode.SemanticTokensBuilder(legend);
        for (const { start, end, type } of scanned(document).tokens) {
          const from = document.positionAt(start);
          const to = document.positionAt(end);
          for (let line = from.line; line <= to.line; line++) {
            const left = line === from.line ? from.character : 0;
            const right = line === to.line ? to.character : document.lineAt(line).text.length;
            if (right > left) builder.push(line, left, right - left, tokenTypes.indexOf(type));
          }
        }
        return builder.build();
      },
    }, legend),
    vscode.languages.registerCompletionItemProvider(language, {
      provideCompletionItems(document, position) {
        const offsets = completionRange(scanned(document), document.offsetAt(position));
        if (!offsets) return [];
        const start = document.positionAt(offsets.start);
        const replaceCommand = new vscode.Range(start, document.positionAt(offsets.end));
        return instructions.map((instruction) => {
          const [opcode, name, description, operand] = instruction;
          const item = new vscode.CompletionItem({ label: opcode, detail: ' ' + name, description },
            vscode.CompletionItemKind.Keyword);
          item.detail = description;
          item.filterText = [opcode, name, description].join(' ');
          if (offsets.instruction && offsets.instruction[3] === operand) {
            item.range = new vscode.Range(start, document.positionAt(offsets.opcodeEnd));
            item.insertText = opcode;
          } else {
            item.range = replaceCommand;
            item.insertText = new vscode.SnippetString(instructionSnippet(instruction));
          }
          return item;
        });
      },
    }, ...'0123456789'),
  );

  const diagnostics = vscode.languages.createDiagnosticCollection(language);
  const status = vscode.languages.createLanguageStatusItem('charless.validation', language);
  status.name = 'Charless 構文検査';
  status.text = 'Charless 構文検査';
  status.command = {
    command: 'workbench.action.openSettings',
    title: 'CLI のパスを設定',
    arguments: ['charless.cli.path'],
  };
  const jobs = new Map();

  function cancel(key) {
    const job = jobs.get(key);
    if (!job) return;
    clearTimeout(job.timer);
    job.controller.abort();
    jobs.delete(key);
  }

  function schedule(document) {
    const key = document.uri.toString();
    cancel(key);
    diagnostics.delete(document.uri);
    if (document.languageId !== language) return;
    if (!vscode.workspace.isTrusted) {
      status.detail = 'CLI による構文検査は信頼済みワークスペースで利用できます。';
      return;
    }
    const job = { version: document.version, controller: new AbortController() };
    job.timer = setTimeout(() => validate(document, key, job), 250);
    jobs.set(key, job);
  }

  async function validate(document, key, job) {
    const isCurrent = () => jobs.get(key) === job &&
      !document.isClosed && document.languageId === language && document.version === job.version;
    try {
      if (!isCurrent()) return;
      const source = document.getText();
      const cli = vscode.workspace.getConfiguration('charless').get('cli.path') ||
        (process.platform === 'win32' ? '63.exe' : '63');
      const result = await checkSource(cli, source, job.controller.signal);
      if (!isCurrent()) return;
      if (result) {
        const offsets = diagnosticOffsets(source, result);
        if (!offsets) throw new Error('Charless CLI が文書外の診断位置を返しました。');
        const range = new vscode.Range(document.positionAt(offsets.start), document.positionAt(offsets.end));
        const diagnostic = new vscode.Diagnostic(range, result.message, vscode.DiagnosticSeverity.Error);
        diagnostic.source = 'Charless';
        diagnostic.code = result.raw;
        diagnostics.set(document.uri, [diagnostic]);
      }
      status.severity = vscode.LanguageStatusSeverity.Information;
      status.detail = 'Charless CLI で構文を検査します。';
    } catch (error) {
      if (!isCurrent()) return;
      status.severity = vscode.LanguageStatusSeverity.Warning;
      status.detail = error.message;
    } finally {
      if (jobs.get(key) === job) jobs.delete(key);
    }
  }

  function scheduleOpenDocuments() {
    for (const document of vscode.workspace.textDocuments) {
      if (document.languageId === language) schedule(document);
    }
  }
  context.subscriptions.push(
    diagnostics,
    status,
    { dispose() { for (const key of jobs.keys()) cancel(key); } },
    vscode.workspace.onDidOpenTextDocument((document) => {
      if (document.languageId === language) schedule(document);
    }),
    vscode.workspace.onDidChangeTextDocument(({ document }) => {
      if (document.languageId === language) schedule(document);
    }),
    vscode.workspace.onDidCloseTextDocument((document) => {
      cancel(document.uri.toString());
      diagnostics.delete(document.uri);
    }),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration('charless.cli.path')) scheduleOpenDocuments();
    }),
    vscode.workspace.onDidGrantWorkspaceTrust(scheduleOpenDocuments),
  );
  scheduleOpenDocuments();
}

module.exports = { activate };
