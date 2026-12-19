import * as vscode from 'vscode';
import { checkSource, diagnosticOffsets } from './check';
import { completionRange, instructionSnippet, instructions, scan, tokenTypes, type SourceScan } from './language';

interface VersionedScan extends SourceScan {
  readonly version: number;
}

interface ValidationJob {
  readonly version: number;
  readonly controller: AbortController;
  readonly timer: ReturnType<typeof setTimeout>;
}

const language = 'charless';
const legend = new vscode.SemanticTokensLegend([...tokenTypes]);

export function activate(context: vscode.ExtensionContext): void {
  const documents = new WeakMap<vscode.TextDocument, VersionedScan>();
  function scanned(document: vscode.TextDocument): VersionedScan {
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
        const syntax = scanned(document);
        const caret = document.offsetAt(position);
        const offsets = completionRange(syntax, caret);
        if (!offsets) return [];
        const prefix = syntax.source.slice(offsets.start, caret);
        const start = document.positionAt(offsets.start);
        const replaceCommand = new vscode.Range(start, document.positionAt(offsets.end));
        const items = instructions.filter(([opcode]) => opcode.startsWith(prefix))
          .map((instruction) => {
            const [opcode, name, description, operand] = instruction;
            const item = new vscode.CompletionItem({ label: opcode, detail: ' ' + name, description },
              vscode.CompletionItemKind.Keyword);
            item.detail = description;
            item.filterText = opcode;
            if (offsets.tail && offsets.tail.operand === operand) {
              item.range = new vscode.Range(start, document.positionAt(offsets.opcodeEnd));
              item.insertText = offsets.tail.needsSeparator ? opcode + '200' : opcode;
            } else {
              item.range = replaceCommand;
              item.insertText = new vscode.SnippetString(instructionSnippet(instruction));
            }
            return item;
          });
        return new vscode.CompletionList(items, true);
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
  const jobs = new Map<string, ValidationJob>();
  const scheduledVersions = new WeakMap<vscode.TextDocument, number>();

  function cancel(key: string): void {
    const job = jobs.get(key);
    if (!job) return;
    clearTimeout(job.timer);
    job.controller.abort();
    jobs.delete(key);
  }

  function schedule(document: vscode.TextDocument, force = false): void {
    if (document.languageId !== language) return;
    if (!force && scheduledVersions.get(document) === document.version) return;
    scheduledVersions.set(document, document.version);
    const key = document.uri.toString();
    cancel(key);
    if (!vscode.workspace.isTrusted) {
      diagnostics.delete(document.uri);
      status.detail = 'CLI による構文検査は信頼済みワークスペースで利用できます。';
      return;
    }
    const job: ValidationJob = {
      version: document.version,
      controller: new AbortController(),
      timer: setTimeout(() => void validate(document, key, job), 250),
    };
    jobs.set(key, job);
  }

  async function validate(document: vscode.TextDocument, key: string, job: ValidationJob): Promise<void> {
    const isCurrent = () => jobs.get(key) === job &&
      !document.isClosed && document.languageId === language && document.version === job.version;
    try {
      if (!isCurrent()) return;
      const source = document.getText();
      const setting = vscode.workspace.getConfiguration('charless').get<unknown>('cli.path', '');
      const result = await checkSource(setting, source, job.controller.signal);
      if (!isCurrent()) return;
      if (result) {
        const offsets = diagnosticOffsets(source, result);
        if (!offsets) throw new Error('Charless CLI が文書外の診断位置を返しました。');
        const range = new vscode.Range(document.positionAt(offsets.start), document.positionAt(offsets.end));
        const diagnostic = new vscode.Diagnostic(range, result.message, vscode.DiagnosticSeverity.Error);
        diagnostic.source = 'Charless';
        diagnostic.code = result.raw;
        diagnostics.set(document.uri, [diagnostic]);
      } else {
        diagnostics.delete(document.uri);
      }
      status.severity = vscode.LanguageStatusSeverity.Information;
      status.detail = 'Charless CLI で構文を検査します。';
    } catch (error) {
      if (!isCurrent()) return;
      diagnostics.delete(document.uri);
      status.severity = vscode.LanguageStatusSeverity.Warning;
      status.detail = error instanceof Error ? error.message : 'Charless CLI の構文検査に失敗しました。';
    } finally {
      if (jobs.get(key) === job) jobs.delete(key);
    }
  }

  function scheduleOpenDocuments() {
    for (const document of vscode.workspace.textDocuments) schedule(document, true);
  }
  context.subscriptions.push(
    diagnostics,
    status,
    { dispose() { for (const key of jobs.keys()) cancel(key); } },
    vscode.workspace.onDidOpenTextDocument((document) => schedule(document)),
    vscode.workspace.onDidChangeTextDocument(({ document }) => schedule(document)),
    vscode.workspace.onDidCloseTextDocument((document) => {
      cancel(document.uri.toString());
      scheduledVersions.delete(document);
      diagnostics.delete(document.uri);
    }),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration('charless.cli.path')) scheduleOpenDocuments();
    }),
    vscode.workspace.onDidGrantWorkspaceTrust(scheduleOpenDocuments),
  );
  scheduleOpenDocuments();
}
