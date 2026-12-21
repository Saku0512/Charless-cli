# Charless

Charless は、数字だけでプログラムを書くスタック型言語です。コンパイラ `63` は `.63` ファイルから Windows x64 または Linux x86-64 向けの実行ファイルを生成します。

**CLI のサブコマンドは2桁、命令と予約語は3桁、エラーコードは4桁**です。例えば `010` は文字列を出力する命令、`3200` は区切りが足りないことを示すエラーコードです。

**[ブラウザで Charless Playground を開く](https://saku0512.github.io/Charless-cli/)**

インストールなしでサンプルを編集・実行できます。手元の `.63` ファイルも開けます。ソースと入力はブラウザ内で処理します。

## インストール

### デスクトップ版（開発版）

1 回のインストールで、オフラインで編集・実行できる **Charless** と、ターミナルで使う **`63`** が入ります。v1.0.0 には GUI は含まれません。

| OS | インストーラー | CLI |
| --- | --- | --- |
| Windows x64 | `Charless-Setup.exe` | `63 61`・`63 63`・`63 64`・`63 66`・`63 68`・`63 69`・`63 72`・`63 74`・`63 76`・コンパイル |
| Ubuntu 24.04 amd64 | `Charless-linux-amd64.deb` | `63 61`・`63 63`・`63 64`・`63 66`・`63 68`・`63 69`・`63 72`・`63 74`・`63 76`・コンパイル |
| Ubuntu 24.04 arm64 | `Charless-linux-arm64.deb` | `63 63`・`63 64`・`63 66`・`63 68`・`63 69`・`63 72`・`63 74`・`63 76` |
| macOS Apple Silicon | `Charless-macos-arm64.pkg` | `63 63`・`63 64`・`63 66`・`63 68`・`63 69`・`63 72`・`63 74`・`63 76` |

[開発版の入手方法・インストール・削除](docs/install.md#デスクトップ版開発版) · [デスクトップ版のビルド](docs/release.md)

### Windows x64

[最新の正式版](https://github.com/Saku0512/Charless-cli/releases/latest) から `Charless-Setup.exe` と `Charless-Setup.exe.sha256` を取得し、[SHA-256 の照合とセットアップ](docs/install.md#windows-x64) に従ってください。[コマンドプロンプトからのインストール](docs/install.md#コマンドプロンプトからインストールする) にも対応しています。WSL や GCC は不要です。

**Windows 版は未署名です。** 発行元を確認できないため、Windows が警告を表示する場合があります。

### Linux x86-64

CLI だけをインストールする場合は、[必要なツール](docs/install.md#linux-x86-64) を用意し、次のコマンドで `main` ブランチからビルドします。

```sh
curl -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/main/install.sh | sh
export PATH="$HOME/.local/bin:$PATH"
```

## CLI のヘルプとバージョン（開発版）

`63 68` でそのCLIが実装しているコマンドと引数を確認し、`63 76` で実際にビルドされたバージョンを確認できます。どちらもソースファイルは不要です（PowerShell: `63.exe 68`、`63.exe 76`）。

[バージョン表示と対応環境](docs/usage.md#ヘルプとバージョンを確認する開発版)

## Hello, World!

次の4行を [001.63](tests/001.63) として保存し、そのフォルダーでターミナルを開きます。

```text
0102002723101310831083111244232200
0102002873111311431083100233200
210200
000200
```

開発版の Windows x64・Linux x86-64 では `63 61 001.63` で[アセンブリを出力](docs/usage.md#出力ファイルを指定する)できます。実行ファイルは作成しません。

開発版の `63 63 001.63` は、実行前に[構文とジャンプ先を検査](docs/usage.md#構文とジャンプ先を検査する開発版)します。成功時は何も表示せず、終了コードは `0` です。

`63 64 001.63` で、バイト位置・命令名・引数を[命令一覧](docs/usage.md#命令一覧を表示する開発版)として確認できます。

ファイルを作らずに試すには、`63 69`（PowerShell は `63.exe 69`）で[対話実行](docs/usage.md#対話実行する開発版)を開始します。入力した行をまたいでスタック・変数・ヒープが残ります。

開発版では `63 72 001.63`（PowerShell は `63.exe 72 '001.63'`）で直接実行できます。実行ファイルは作成しません。[VM の使い方と Linux ARM64・macOS でのビルド](docs/vm.md)も参照してください。

`63 74 001.63` でステップ実行、ブレークポイント、スタック・変数・ヒープの確認を行えます。プログラム出力とデバッグ表示は別ストリームです。[CLI デバッグの操作方法](docs/vm.md#cli-デバッグ63-74)を参照してください。

連結されたプログラムは `63 66 001.63` で[1命令ずつ整形](docs/usage.md#命令ごとに整形する開発版)できます。ジャンプ先を再計算して標準出力に表示します。元ファイルを更新するときだけ `63 66 77 001.63` と指定します。

### Windows

インストール後に PowerShell を開き直してください。

```powershell
& '63.exe' '001.63'
.\63.out.exe
```

### Linux x86-64 での実行

```sh
63 001.63
./63.out
```

### 実行結果

```text
Hello, World!
```

[数字列の読み方と計算の例](docs/usage.md) では、最初の `H` がなぜ `272` になるのかを解説します。

## ドキュメント

- [VS Code 拡張のインストールと動作確認](vscode/README.md)
- [Playground の使い方と開発手順](playground/README.md)
- [デバッガでスタック・変数・ヒープを確認する](playground/README.md#メモリの確認)
- [インストール・更新・削除](docs/install.md) — `install.bat`、バージョン指定、配置先
- [コンパイラの使い方とサンプル](docs/usage.md) — 計算、文字列比較、配列、アセンブリ出力
- [言語仕様と命令セット](command-set.md) · [エラーコード一覧](docs/errors.md)
- [各 OS のビルドとリリース](docs/release.md) · [Code signing policy](docs/code-signing.md)

## ライセンス

Charless は [MIT License](LICENSE) で提供します。Windows 版に同梱する [flat assembler のライセンス](https://github.com/tgrysztar/fasm/blob/225ce90e81e69877ab42505f7713e3d3fd531d42/LICENSE.TXT) もご確認ください。
