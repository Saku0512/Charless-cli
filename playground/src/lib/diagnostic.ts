import type { VmDiagnostic } from './vm';

const messages: Record<number, string> = {
  3001: '数字が必要です。余分な文字や空の数値を確認してください。',
  3002: '文字コードの桁数には 1〜9 を指定してください。',
  3003: '命令番号を3桁で指定してください。',
  3063: '変数 ID とジャンプ先は63桁以内で指定してください。',
  3064: '文字列のバイト値（0〜255）、変数 ID またはジャンプ先が表現範囲外です。',
  3200: '区切りの 200 が必要です。',
  3900: '命令の途中にコメントがあります。',
  3901: '複数行コメントを 901200 で閉じてください。',
  3990: '数値の前に 990 が必要です。',
  4000: '未定義の命令です。',
  4700: 'ジャンプ先には命令の先頭かファイル末尾を指定してください。',
  5001: 'スタックを拡張できません。',
  5002: 'スタックの値が足りません。',
  5200: 'ヒープの要素数が範囲外です。',
  5201: 'ヒープのアドレスが無効です。',
  5202: 'ヒープの範囲外です。添字と文字列の終端を確認してください。',
  5203: '解放済みか再確保前のアドレスです。',
  5204: '解放・再確保にはブロックの先頭を指定してください。',
  5205: '文字列の各セルを 0〜255 に収めてください。',
  5256: '変数 ID は 0〜255 で指定してください。',
  6101: '入力形式を確認してください。100 と 102 には桁数付きの文字コードが必要です。',
  6603: '0 で割ることはできません。',
  6604: '0 で割った余りは求められません。',
  8001: 'VM のメモリを確保できません。',
};

// VM diagnostics use one-based UTF-8 bytes. CodeMirror uses UTF-16 and
// represents every line break (including CRLF) with one document unit.
export function diagnostic(source: string, { code, opcode, position }: VmDiagnostic) {
  const numeric = String(code) + String(opcode).padStart(3, '0') + position;
  const message = messages[code] ?? '実行中にエラーが発生しました。';
  if (!position) return { numeric, message };
  const bytes = new TextEncoder().encode(source);
  const before = new TextDecoder('utf-8', { ignoreBOM: true })
    .decode(bytes.subarray(0, position - 1))
    .replace(/\r\n?/g, '\n');
  return {
    numeric,
    message,
    offset: before.length,
    line: before.split('\n').length,
    column: before.length - before.lastIndexOf('\n'),
    position,
  };
}
