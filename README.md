# Charless

Charless は数字でプログラムを書くスタック型言語です。ソースファイルの拡張子は `.63`、コンパイラのコマンドは `63` です。`63` は小文字の `c` の ASCII コード `0x63` に由来します。

Windows x64 ではコンパイラも生成したプログラムもネイティブで動作します。WSL、GCC、winget は不要です。Linux x86-64 にも対応しています。

[Windows へのインストール](#windows-x64) · [Linux へのインストール](#linux-x86-64) · [Hello, World!](#hello-world) · [ヒープを使った配列](#ヒープを使った配列) · [言語仕様](command-set.md) · [エラーコード](docs/errors.md) · [Code signing policy](docs/code-signing.md) · [MIT License](LICENSE)

## インストール

### Windows x64

**Windows 版は正式版・RC 版ともに未署名です。** Windows が発行元を確認できず、警告を表示する場合があります。SHA-256 でダウンロードした内容の一致を確認できますが、発行元の証明にはなりません。[Code signing policy](docs/code-signing.md) も参照してください。

1. [最新の正式版](https://github.com/Saku0512/Charless-cli/releases/latest) の **Assets** から `Charless-Setup.exe` と `Charless-Setup.exe.sha256` を同じフォルダーに保存します。
2. そのフォルダーで PowerShell を開き、以下のコマンドで SHA-256 を照合します。一致した場合のみセットアップが起動します。

```powershell
& {
    $hash = (Get-FileHash .\Charless-Setup.exe -Algorithm SHA256 -ErrorAction Stop).Hash
    $expected = (Get-Content .\Charless-Setup.exe.sha256 -Raw -ErrorAction Stop).TrimEnd()
    if ($expected -ne "$hash  Charless-Setup.exe") { throw 'SHA-256 mismatch' }
    Start-Process .\Charless-Setup.exe
}
```

セットアップは `%LOCALAPPDATA%\Programs\Charless` に `63.exe` とアセンブラを配置し、ユーザーの `PATH` に追加します。管理者権限は不要です。ターミナルを開き直して [Hello, World!](#hello-world) を実行してください。更新には新しいセットアップを使います。削除は Windows の「インストールされているアプリ」から行えます。

#### コマンドプロンプトからインストールする

`install.bat` は最新の正式版からセットアップと SHA-256 ファイルを取得します。照合に成功すると未署名であることを表示してサイレントインストールし、ユーザーの `PATH` にインストール先を追加します。プレリリースは取得しません。

```bat
curl.exe -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/main/install.bat -o install.bat && call install.bat
```

### Linux x86-64

curl、tar、make、GCC、binutils、awk と標準の開発用ヘッダーが必要です。GCC はインストール後もリンクに使います。

```sh
curl -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/main/install.sh | sh
export PATH="$HOME/.local/bin:$PATH"
```

既定のインストール先は `~/.local/bin/63` です。再実行で更新できます。シェルの設定ファイルは変更しません。保存したスクリプトを実行する場合は `CHARLESS_PREFIX` で配置先の親ディレクトリ、`CHARLESS_REF` で取得元のタグまたはコミットを指定できます。

削除する場合は `~/.local/bin/63` と `~/.local/share/licenses/Charless/LICENSE` を削除します。`CHARLESS_PREFIX` を指定した場合は `~/.local` をそのパスに読み替えてください。

## ライセンス

Charless は [MIT License](LICENSE) で提供します。Windows 版には `LICENSE.txt` を同梱します。同梱の flat assembler には[上流のライセンス](https://github.com/tgrysztar/fasm/blob/225ce90e81e69877ab42505f7713e3d3fd531d42/LICENSE.TXT)が適用され、インストール先の `FASM-LICENSE.txt` で確認できます。

## Hello, World!

以下のコードを `hello.63` に保存します。

```text
01020027231013108310831112442322873111311431083100233200
```

開発版では `63 run hello.63`（PowerShell は `63.exe run hello.63`）で直接実行できます。実行ファイルは作成しません。[VM の使い方と Linux ARM64・macOS でのビルド](docs/vm.md)も参照してください。

### Windows

新しく開いた PowerShell で実行します。数字だけのコマンド名は数値と解釈されるため、実行ファイル名を指定します。

```powershell
& '63.exe' hello.63
.\63.out.exe
```

コマンドプロンプトでは `63 hello.63` でコンパイルできます。既定の出力は `63.out.exe` です。`63.exe hello.63 -o hello.exe` で出力名を変更できます。生成したプログラムは Windows x64 上で単体で実行できます。

### Linux

リポジトリ直下で `make` した場合は `./63 hello.63` でコンパイルできます。

```console
$ 63 hello.63
$ ./63.out
Hello, World!
```

出力ファイル名は既定で `63.out` です。`63 hello.63 -o hello` のように指定すると、`./hello` で実行できます。

## アセンブリの出力とリンク

Linux は GNU アセンブラ用、Windows は FASM 用のコードを出力します。`.s` は生成した OS と同じ環境で使ってください。Windows のコマンド例は `63.exe -s hello.63` と `63.exe hello.s -o hello.exe` です。

`63 -s hello.63` は作業ディレクトリの `hello.s` にアセンブリを保存します。同名のファイルを残したい場合は `63 -s hello.63 -o other.s` で別名を指定してください。通常のコンパイルでは中間ファイルを一時領域に作成します。

`63 hello.s -o hello` はアセンブリをリンクします。`.s` 入力には `-s` を指定できません。いずれの形式でも入力と同じファイルを出力先に指定するとエラーになります。

## ヒープを使った配列

変数 ID は 0〜255 です。要素数を実行時に決めたいときは、`520` でヒープに配列を確保して先頭アドレスを変数に保存します。各要素には任意精度整数を 1 個格納できます。添字は 0 始まりで、2 番目の要素のアドレスは先頭に 1 を加えた値です。

| 命令 | 操作 | スタックの変化（右端がトップ） |
| --- | --- | --- |
| `520` MALLOC | 0 で初期化した配列を確保 | `[要素数] → [先頭アドレス]` |
| `521` FREE | 配列を解放 | `[先頭アドレス] → []` |
| `522` REALLOC | 要素数を変更 | `[先頭アドレス, 新しい要素数] → [新しい先頭アドレス]` |
| `523` STORE_INDIRECT | 要素に書き込む | `[アドレス, 値] → []` |
| `524` LOAD_INDIRECT | 要素を読み出す | `[アドレス] → [値]` |

[heap.63](tests/heap.63) は 2 要素の配列を確保し、2 番目に `42` を保存します。3 要素に拡張した後、同じ要素を読み出して `42` を表示し、配列を解放します。

```text
5002009902200 520200 5102009900200
5112009900200 5002009901200 600200 50020099042200 523200
5112009900200 5002009903200 522200 5102009900200
5112009900200 5002009901200 600200 524200 020200
5112009900200 521200
```

3 行目の `522200` の直後にある `5102009900200` で、変数 0 を新しい先頭アドレスに更新しています。変更前のアドレスは無効です。[ヒープの仕様とエラー条件](command-set.md#ヒープ命令) も参照してください。

## 文字列を比較する

`102200102200800200020200` は入力を 2 回読み、`800` で内容を比較して、一致なら `1`、不一致なら `0` を表示します。例えば `265 265` は「A」と「A」、`265 266` は「A」と「B」です。

`102` は入力ごとに新しいヒープ領域を確保します。[eqs.63](tests/eqs.63) は、比較が終わってから `521` で両方の領域を解放する例です。

## 任意精度整数とチューリング完全性

Linux と Windows の両方で、整数の桁数は利用可能なメモリに応じて伸びます。既存の命令だけで 2 個のカウンタを増減し、ゼロ判定で分岐できます。メモリに上限を設けない理論モデルではチューリング完全です。[仕様書の説明と命令の対応表](command-set.md#チューリング完全性) を参照してください。

[サンプル](tests/counters.63) で、2 個のカウンタを使って符号なし 64 ビットの最大値に 3 を足します。

```sh
63 tests/counters.63
echo "18446744073709551615 3" | ./63.out
# 18446744073709551618
```

```powershell
& '63.exe' tests\counters.63
'18446744073709551615 3' | .\63.out.exe
# 18446744073709551618
```

## 命令とエラーコードの桁数

| 桁数 | 用途 | 例 |
| --- | --- | --- |
| **3桁固定** | ソースコードに書く命令・予約語 | `500`（PUSH）、`200`（区切り）、`990`（数値の開始） |
| **4桁固定** | コンパイル時や実行時に出力するエラーコード | `3200`（区切り不足）、`6603`（ゼロ除算） |

エラーコードはエラーの種類を識別する番号で、命令として実行できません。数値や文字列のデータは可変長です。例えば `5002009906603200020200` は数値 `6603` をスタックに積んで表示します。

## エラーの読み方

エラー出力は、先頭4桁のエラーコード、続く3桁の命令番号、残りの位置情報を区切りなしでつないだ数字列です。位置はファイルの先頭を1バイト目として数えます。

例えば `5009901200` をコンパイルすると `32005004` が返ります。`3200` は区切り不足、`500` は対象の命令、`4` は検出位置です。4バイト目の手前に `200` を挿入し、`5002009901200` に直します。

## Windows 用セットアップの作成と配布

### 手元で作成する

Ubuntu x86-64 で初回のみビルド用のツールをインストールします。

```sh
sudo apt-get install make gcc binutils gcc-mingw-w64-x86-64 fasm libc6-i386 nsis curl unzip
```

リポジトリ直下で次のコマンドを実行します。

```sh
make windows-setup
```

[NSIS](https://nsis.sourceforge.io/) が [windows/setup.nsi](windows/setup.nsi) を使って GUI インストーラーを作成します。生成物は `dist/Charless-Setup.exe` と `dist/Charless-Setup.exe.sha256` です。ビルド時に [FASM](https://github.com/tgrysztar/fasm) のソースを取得し、固定した SHA-256 と照合します。ライセンスは `FASM-LICENSE.txt` として同梱します。

### GitHub Actions で配布する

[Native builds](.github/workflows/native.yml) は Linux のテスト後に同じ `make windows-setup` を実行します。Windows ランナーでチェックサムを検証し、インストール、再インストール、コンパイル、生成したプログラムの実行、アンインストールをテストします。

PR では未署名のセットアップと `install.bat` をテストし、公開処理をオフラインで検証します。正式版・RC 版ともにテスト済みの成果物を GitHub Releases の下書きに添付し、公開前後に再取得して照合します。[リリース手順](docs/release.md) を参照してください。

## Debianパッケージの署名確認

以下は過去の Debian パッケージ向けの GPG 署名確認手順です。Windows 版や `install.sh` でのソースビルドには適用されません。

### 1. 公開鍵のインポート

リポジトリに含まれている公開鍵ファイルをインポートします：

```bash
# 公開鍵をインポート
gpg --import gpg-public-key.asc

# または、GitHubから直接インポート
curl -s https://raw.githubusercontent.com/Saku0512/Charless-cli/main/gpg-public-key.asc | gpg --import
```

### 2. 公開鍵の信頼設定（オプション）

```bash
# キーIDを確認
gpg --list-keys --keyid-format LONG | grep "Charless GPG Key"

# キーに署名して信頼する（推奨）
gpg --edit-key B9B12A48239B3B49
# コマンドプロンプトで "trust" と入力し、信頼レベルを選択
```

### 3. パッケージの署名確認

#### `.changes`ファイルから確認（推奨）

```bash
# .changesファイルの署名を確認
dpkg-sig --verify charless_*.changes

# または、GPGで直接確認
gpg --verify charless_*.changes
```

#### `.deb`ファイルから確認

```bash
# .debファイルの署名を確認
dpkg-sig --verify charless_*.deb

# または、debsigsで確認（debsigsパッケージが必要）
debsigs --verify charless_*.deb
```

### 4. 署名確認の結果

正常な場合、以下のようなメッセージが表示されます：

```
Good signature from "Saku0512 (Charless GPG Key) <saku0512sec@gmail.com>"
```

### GPGキー情報

- **キーID**: `B9B12A48239B3B49`
- **フルキーID**: `9D4CA3816FE631A99BF69E0BB9B12A48239B3B49`
- **メールアドレス**: saku0512sec@gmail.com
- **公開鍵ファイル**: `gpg-public-key.asc`
