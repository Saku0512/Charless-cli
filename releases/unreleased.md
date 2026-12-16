# v1.1.0 リリースノート（準備中）

## VM での直接実行

開発版で `63 run 001.63` を使っていた場合は、スクリプトや CI の第1引数を `72` に変更してください。旧形式は数値診断を標準エラーに出して終了します。v1.0.0 には直接実行機能は含まれていません。

Linux・macOS・Windows コマンドプロンプトでは `63 72 001.63`、PowerShell では `63.exe 72 '001.63'` で直接実行できます。

ソースの変更は不要です。Windows x64 と Linux x86-64 では、従来どおり `63 001.63` でコンパイルできます。

各 OS のインストーラーは未署名です。[Code signing policy](https://github.com/Saku0512/Charless-cli/blob/main/docs/code-signing.md) を参照してください。
