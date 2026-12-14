# Windows 版のリリース手順

正式版・RC 版ともに Windows 用セットアップは未署名です。署名サービスへの接続や証明書の登録は不要です。配布ページに未署名であることと [Code signing policy](code-signing.md) へのリンクを記載します。

## 手元でビルドする

Ubuntu x86-64 で、初回のみ次のツールをインストールします。

```sh
sudo apt-get install make gcc binutils gcc-mingw-w64-x86-64 fasm libc6-i386 nsis curl unzip
```

リポジトリ直下で実行します。`make test` は Linux 版をビルドしてテストします。

```sh
make test
make windows-setup
```

[ビルドスクリプト](../windows/build.sh) は [FASM](https://github.com/tgrysztar/fasm) のソースを取得し、固定した SHA-256 と照合してから Windows 用アセンブラをビルドします。[NSIS](https://nsis.sourceforge.io/) が [setup.nsi](../windows/setup.nsi) を使い、次の 2 ファイルを作成します。

- `dist/Charless-Setup.exe` — コンパイラ、アセンブラ、各ライセンスを含むインストーラー
- `dist/Charless-Setup.exe.sha256` — セットアップの SHA-256

Windows でのインストールと削除は [インストール手順](install.md#windows-x64) を参照してください。

## 公開条件

[Native builds](../.github/workflows/native.yml) は PR と手動実行では公開しません。公開方法は次のいずれかです。

| 種類 | 操作 | 結果 |
| --- | --- | --- |
| 正式版（新規タグ） | `releases/vX.Y.Z.md` を新規追加し、`main` に入るコミットの件名を正確に `release: vX.Y.Z` にする | テストしたコミットにタグを作成し Latest として公開 |
| 正式版（既存のコミットを指定） | リリースするコミットに `vX.Y.Z` タグを付けて push | 指定タグを確認して公開 |
| RC | `releases/vX.Y.Z-rc.N.md` を新規追加して `main` にマージ | プレリリースとして公開。Latest は変更しない |

新規ノートは 1 回のマージにつき 1 件です。既存ノートの編集だけでは公開されません。ノートには「未署名」と「Code signing policy」の両方が必要です。タグから直接公開する場合、ノートがなければ未署名の注意書きと自動生成した変更一覧を使います。

`X`、`Y`、`Z` は先頭に余計なゼロのない 0〜65535 の整数、`N` は 1 以上の整数です。`v1.0.0` の Windows バージョンは `1.0.0.0` です。RC では製品表示に `1.0.0-rc.1` のような識別子を付けます。

## 検証と公開

1. Linux のテストとインストールを確認し、NSIS で `Charless-Setup.exe` と `Charless-Setup.exe.sha256` を作成します。
2. Windows で SHA-256、製品情報、バッチ経由のインストール、不正なハッシュの拒否、再インストール、コンパイル、実行、削除を確認します。
3. テストを通過した成果物を同じ ID で取得し、ハッシュを照合して GitHub Releases の下書きに添付します。公開前後に両方を再取得し、テスト済みファイルとバイト単位で比較します。
4. 正式版では [Latest](https://github.com/Saku0512/Charless-cli/releases/latest) とタグの指すコミットを確認します。`install.bat` は Latest から取得します。

同名のリリースや下書きは上書きしません。公開前の照合で失敗した場合は下書きとログを確認してください。公開後の照合に失敗しても自動では取り下げません。
