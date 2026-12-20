# Charless for VS Code

`.63` を Charless として開き、命令、区切り `200`、数値の開始 `990`、数値、文字列データ、コメントを色分けします。命令番号を入力すると先頭の数字が一致する候補を表示し、命令名と日本語の説明も確認できます。引数のある命令では、補完すると引数の位置にカーソルが移動します。部分入力の文字列命令が完全な引数を持つ場合は、命令番号だけを補完して引数を維持します。その数字列が後続命令とも解釈できる場合は、後続命令を保持して新しい引数を挿入する別の候補も表示します。

## インストール

VS Code 1.100 以降が必要です（保存時の文字コードを取得する正式 API を使用します）。ビルド済みの `charless.vsix` を VS Code の拡張機能ビューにある **VSIX からのインストール** で開きます。ターミナルからは次のコマンドを使えます。

```sh
code --install-extension charless.vsix
```

## 構文を検査する

構文診断には `63 63` を利用できる開発版または v1.1.0 以降の Charless CLI が必要です。[CLI の入手方法](https://github.com/Saku0512/Charless-cli/blob/main/docs/install.md)

PATH 上に CLI があれば自動で利用します。別の場所にある場合は、VS Code のユーザー設定 `charless.cli.path` に `63` または `63.exe` の絶対パスを指定してください。Remote SSH や WSL では接続先の拡張ホストが CLI を起動します。

信頼済みワークスペースでは編集中の内容を構文検査し、問題パネルとエディタに数値診断と説明を表示します。旧バージョンの CLI が使われた場合や実行環境に問題がある場合は、言語ステータスに詳細を表示します。CLI がない環境や制限モードでも色分けと補完を利用できます。検査は文書に設定された保存時の文字コードで行うため、Shift_JIS などのコメントや BOM もソースのバイト位置に反映されます。文字コード変換で情報が失われる場合や保存済みファイルとエディタのバイト列が一致しない場合は、検査結果の代わりに警告を表示します。

## 動作確認

1. [sample.63](sample.63) を開きます。ステータスバーの言語モードが **Charless** になり、コメントや連結した命令が色分けされます。
2. 空行で `50` と入力し、補完候補から `500 PUSH` を選びます。`5002009901200` が入り、引数の `1` が選択されます。
3. CLI を設定した状態で `5002009901200` を `5009901200` に変更します。未保存の状態で問題パネルに `32005004` が表示されます。`200` を戻すと診断が消えます。

## ビルドとテスト

Node.js 24 と npm を使います。拡張とテストはTypeScriptで記述し、`npm --prefix vscode run typecheck` で型だけを検査できます。テストとVSIXのビルドでも型を検査します。リポジトリのルートで次を実行すると `vscode/charless.vsix` が生成されます。

```sh
make vm
npm --prefix vscode ci
npm --prefix vscode test
npm --prefix vscode run package
npm --prefix vscode run test:vscode
```

VS Code のテストは一時プロファイルに VSIX をインストールし、`make vm` で生成した CLI を使います。別の CLI を使う場合は `CHARLESS_TEST_CLI`、既存の VS Code を使う場合は Electron 実行ファイルのパスを `VSCODE_EXECUTABLE` に指定します。Linux の画面がない環境では `xvfb-run -a npm --prefix vscode run test:vscode` で実行できます。
