# 旧 Debian パッケージの署名確認

この手順は、過去に配布された Debian パッケージに対応する署名がある場合に使います。現在の [Linux のインストール](install.md#linux-x86-64) はソースからビルドします。Windows 用セットアップの SHA-256 は [Windows の手順](install.md#windows-x64) で照合してください。

## 公開鍵を確認する

リポジトリ直下で [gpg-public-key.asc](../gpg-public-key.asc) のフィンガープリントを表示します。

```sh
gpg --show-keys --with-fingerprint gpg-public-key.asc
```

同梱の公開鍵のフィンガープリントは `9D4C A381 6FE6 31A9 9BF6 9E0B B9B1 2A48 239B 3B49` です。公開鍵の出所を確認してからインポートします。

```sh
gpg --import gpg-public-key.asc
```

## 手元のファイルに応じて検証する

以下のファイル名は例です。実際に取得したファイル名に置き換えてください。

署名付きの `.changes` ファイルがある場合は、GPG で検証します。

```sh
gpg --verify charless_0.0.1_amd64.changes
```

`dpkg-sig` で直接署名された `.deb` ファイルには、次のコマンドを使います。

```sh
dpkg-sig --verify charless_0.0.1_amd64.deb
```

署名が見つからない場合や、署名者の鍵を確認できない場合は、検証済みとして扱わないでください。
