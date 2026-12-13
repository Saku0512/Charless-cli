# Charless

Charless は数字でプログラムを書くスタック型言語です。ソースファイルの拡張子は `.63`、コンパイラのコマンドは `63` です。`63` は小文字の `c` の ASCII コード `0x63` に由来します。

## 命令とエラーコードの桁数

| 桁数 | 用途 | 例 |
| --- | --- | --- |
| **3桁固定** | ソースコードに書く命令・予約語 | `500`（PUSH）、`200`（区切り）、`990`（数値の開始） |
| **4桁固定** | コンパイル時や実行時に出力するエラーコード | `3200`（区切り不足）、`6603`（ゼロ除算） |

エラーコードはエラーの種類を識別する番号で、命令として実行できません。数値や文字列のデータは可変長です。例えば `5002009906603200020200` は数値 `6603` をスタックに積んで表示します。

[言語仕様と命令セット](command-set.md) · [エラーコード一覧](docs/errors.md)

## Hello, World!

以下のコードを `hello.63` に保存します。

```text
01020027231013108310831112442322873111311431083100233200
```

コンパイラのコマンドは `63` です。リポジトリ直下で `make` した場合は `./63 hello.63` でコンパイルできます。

```console
$ 63 hello.63
$ ./63.out
Hello, World!
```

出力ファイル名は既定で `63.out` です。`63 hello.63 -o hello` のように指定すると、`./hello` で実行できます。

## エラーの読み方

エラー出力は、先頭4桁のエラーコード、続く3桁の命令番号、残りの位置情報を区切りなしでつないだ数字列です。位置はファイルの先頭を1バイト目として数えます。

例えば `5009901200` をコンパイルすると `32005004` が返ります。`3200` は区切り不足、`500` は対象の命令、`4` は検出位置です。4バイト目の手前に `200` を挿入し、`5002009901200` に直します。

## Debianパッケージの署名確認

CharlessのDebianパッケージ（`.deb`ファイル）はGPG署名されています。ダウンロードしたパッケージの署名を確認するには、以下の手順を実行してください。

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
