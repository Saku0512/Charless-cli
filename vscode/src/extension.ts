import * as vscode from 'vscode';
import { checkSource, encodedDiagnosticOffsets, SourceEncodingError, type SourceEncoding } from './check';
import { completionEdits, scan, tokenTypes, type SourceScan } from './language';

interface VersionedScan extends SourceScan {
  readonly version: number;
}

interface ValidationVersion {
  readonly version: number;
  readonly encoding: string;
}

interface ValidationJob extends ValidationVersion {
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
        const sortCounts = new Map<string, number>();
        const items = completionEdits(syntax, caret, document.encoding).map(({
          instruction, start, end, text, snippet, alternative, unverified, replacesInferredOperand, restoresMissingSeparator, requiresOperandEdit, preservesSuccessor,
        }) => {
          const [opcode, name, description] = instruction;
          const qualification = requiresOperandEdit ? '（変数 ID の修正が必要' +
            (preservesSuccessor ? '・後続命令を保持' : '') + (unverified ? '・後続入力の構文未検証' : '') + '）'
            : unverified && preservesSuccessor ? '（後続入力を保持・構文未検証）'
            : unverified ? (replacesInferredOperand ? '（既存引数を置換・構文未検証）'
              : restoresMissingSeparator ? '（既存引数を保持して区切りを補う・構文未検証）' : '（構文未検証）')
            : preservesSuccessor ? restoresMissingSeparator ? '（後続命令を保持して区切りを補う）'
              : replacesInferredOperand ? '（後続命令を保持して引数を置換）' : '（後続命令を保持して引数を挿入）'
            : restoresMissingSeparator ? '（既存引数を保持して区切りを補う）'
            : replacesInferredOperand ? '（既存引数を置換）'
            : alternative ? '（後続命令を保持して引数を挿入）' : '';
          const detail = ' ' + name + qualification;
          const item = new vscode.CompletionItem({ label: opcode, detail, description },
            vscode.CompletionItemKind.Keyword);
          item.detail = description;
          item.filterText = opcode;
          const ordinal = sortCounts.get(opcode) ?? 0;
          item.sortText = opcode + ordinal;
          sortCounts.set(opcode, ordinal + 1);
          item.range = new vscode.Range(document.positionAt(start), document.positionAt(end));
          item.insertText = snippet ? new vscode.SnippetString(text) : text;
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
  const scheduledVersions = new WeakMap<vscode.TextDocument, ValidationVersion>();
  const validationStates = new WeakMap<vscode.TextDocument, {
    severity: vscode.LanguageStatusSeverity;
    detail: string;
  }>();

  function refreshStatus(): void {
    const document = vscode.window.activeTextEditor?.document;
    const state = document && document.languageId === language ? validationStates.get(document) : undefined;
    status.severity = state?.severity ?? vscode.LanguageStatusSeverity.Information;
    status.detail = !vscode.workspace.isTrusted
      ? 'CLI による構文検査は信頼済みワークスペースで利用できます。'
      : state?.detail ?? 'Charless CLI の構文検査を待機しています。';
  }

  function setStatus(document: vscode.TextDocument, severity: vscode.LanguageStatusSeverity, detail: string): void {
    validationStates.set(document, { severity, detail });
    refreshStatus();
  }


  function cancel(key: string): void {
    const job = jobs.get(key);
    if (!job) return;
    clearTimeout(job.timer);
    job.controller.abort();
    jobs.delete(key);
  }

  function schedule(document: vscode.TextDocument, force = false): void {
    if (document.languageId !== language) return;
    const version = { version: document.version, encoding: document.encoding };
    const previous = scheduledVersions.get(document);
    if (!force && previous?.version === version.version && previous.encoding === version.encoding) return;
    scheduledVersions.set(document, version);
    const key = document.uri.toString();
    cancel(key);
    if (!vscode.workspace.isTrusted) {
      diagnostics.delete(document.uri);
      validationStates.delete(document);
      refreshStatus();
      return;
    }
    const job: ValidationJob = {
      ...version,
      controller: new AbortController(),
      timer: setTimeout(() => void validate(document, key, job), 250),
    };
    jobs.set(key, job);
  }

  async function validate(document: vscode.TextDocument, key: string, job: ValidationJob): Promise<void> {
    const isCurrent = () => jobs.get(key) === job &&
      !document.isClosed && document.languageId === language && document.version === job.version &&
      document.encoding === job.encoding;
    try {
      if (!isCurrent()) return;
      const source = document.getText();
      const setting = vscode.workspace.getConfiguration('charless').get<unknown>('cli.path', '');
      const format = { encoding: job.encoding };
      const encoding: SourceEncoding = {
        name: job.encoding,
        encode: (text) => vscode.workspace.encode(text, format),
        decode: (bytes) => vscode.workspace.decode(bytes, format),
        ...(!document.isDirty && !document.isUntitled &&
          (document.uri.scheme === 'file' || document.uri.scheme === 'vscode-remote')
          ? { savedBytes: await vscode.workspace.fs.readFile(document.uri) } : {}),
      };
      if (!isCurrent()) return;
      const result = await checkSource(setting, source, job.controller.signal, encoding);
      if (!isCurrent()) return;
      if (result) {
        const offsets = await encodedDiagnosticOffsets(source, result, encoding, job.controller.signal);
        if (!isCurrent()) return;
        if (!offsets) throw new Error('Charless CLI が文書外の診断位置を返しました。');
        const range = new vscode.Range(document.positionAt(offsets.start), document.positionAt(offsets.end));
        const diagnostic = new vscode.Diagnostic(range, result.message, vscode.DiagnosticSeverity.Error);
        diagnostic.source = 'Charless';
        diagnostic.code = result.raw;
        diagnostics.set(document.uri, [diagnostic]);
      } else {
        diagnostics.delete(document.uri);
      }
      setStatus(document, vscode.LanguageStatusSeverity.Information, 'Charless CLI で構文を検査します。');
    } catch (error) {
      if (!isCurrent()) return;
      const message = error instanceof Error ? error.message : 'Charless CLI の構文検査に失敗しました。';
      if (error instanceof SourceEncodingError) {
        const warning = new vscode.Diagnostic(new vscode.Range(0, 0, 0, 0), message,
          vscode.DiagnosticSeverity.Warning);
        warning.source = 'Charless';
        warning.code = 'encoding';
        diagnostics.set(document.uri, [warning]);
      } else {
        diagnostics.delete(document.uri);
      }
      setStatus(document, vscode.LanguageStatusSeverity.Warning, message);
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
    vscode.window.onDidChangeActiveTextEditor(refreshStatus),
    vscode.workspace.onDidOpenTextDocument((document) => schedule(document)),
    vscode.workspace.onDidChangeTextDocument(({ document }) => schedule(document)),
    vscode.workspace.onDidCloseTextDocument((document) => {
      cancel(document.uri.toString());
      scheduledVersions.delete(document);
      validationStates.delete(document);
      diagnostics.delete(document.uri);
      refreshStatus();
    }),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration('charless.cli.path')) scheduleOpenDocuments();
    }),
    vscode.workspace.onDidGrantWorkspaceTrust(scheduleOpenDocuments),
  );
  refreshStatus();
  scheduleOpenDocuments();
}
