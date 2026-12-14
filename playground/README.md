# Charless Playground

[Playground を開く](https://saku0512.github.io/Charless-cli/)

初回は組み込みの Hello, World! が実行されます。ファイルを開いたときやサンプルを切り替えたときは、自分で「実行」を押してください。ソースコードと標準入力はサーバーに送信されません。

## 使い方

- 「サンプル」から「2つの整数の加算」を選び、標準入力に `39 3` を入れて「実行」を押すと、標準出力に `42` と表示されます。入力が足りないときは、出力欄の下に追加入力すると続きから実行できます。
- 「開く」で UTF-8 の `.63` ファイルを読み込みます。「保存」で手元にコピーをダウンロードします。エディタを変更すると実行は停止し、次の実行は新しい VM で始まります。
- 実行は Ctrl + Enter、保存は Ctrl + S、停止は Esc です。macOS では Ctrl の代わりに Command を使います。
- エラー時は[数値診断](../docs/errors.md)と説明を表示します。位置のリンクで該当箇所に移動できます。診断の位置は元ファイルの UTF-8 バイト数で、先頭が 1 です。改行とコメントも数えます。

読み込むファイルと1回の実行の出力はそれぞれ 1 MiB まで、VM のメモリ上限は 128 MiB です。出力は UTF-8 として表示します。無限ループは「停止」で中断できます。

## 開発

Node.js 24、npm、Zig 0.14.1 を使います。リポジトリのルートから実行します。

```sh
cd playground
npm ci
npm run dev
```

`http://localhost:5173/Charless-cli/` を開きます。`zig` が PATH にない場合は、環境変数 `ZIG` に実行ファイルのパスを指定できます。C コードを変更したら `npm run wasm` で再ビルドしてからページを再読み込みしてください。

```sh
npm run build
npx playwright install --only-shell chromium
npm test
```

ブラウザテストでは静的ビルドを `/Charless-cli/` 配下に置きます。手元で別の Chromium を使う場合は `CHROMIUM_PATH` に実行ファイルのパスを指定します。

## 構成と公開

- `wasm.sh` で `src/tokenizer.c`、`src/vm.c` と `bridge.c` を Wasm にコンパイルします。ホスト側のファイルやネットワークにアクセスするインポートはありません。
- `src/lib/vm.worker.js` は実行ごとに起動し、停止時には Worker ごと破棄します。入力が不足したときは命令を実行する直前で待ちます。
- `src/lib/editor.js` で CodeMirror の表示と改行の保持、`src/lib/files.js` でブラウザのファイル操作を扱います。
- GitHub のリポジトリ設定で **Pages → Build and deployment → Source** を **GitHub Actions** に設定します。[公開ワークフロー](../.github/workflows/playground.yml) は PR でビルドとテストを行い、`main` への対象ファイルの変更時に限り自動公開します。`main` で手動実行することもできます。
- 別のパスに配信する場合、ビルドとテストの両方で `BASE_PATH` を指定します。末尾のスラッシュは省き、ルート配信では空文字にします。
