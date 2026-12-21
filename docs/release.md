# デスクトップ版と CLI のリリース手順

正式版・RC 版ともに各 OS のインストーラーは未署名です。署名サービスへの接続や証明書の登録は不要です。配布ページに未署名であることと [Code signing policy](code-signing.md) へのリンクを記載します。

## 手元でビルドする

[デスクトップ用 CI](../.github/workflows/desktop.yml) では Web 版と同じ画面を組み込み、各 OS のランナーで Tauri 2 をビルドします。手元では Node.js 24、Zig 0.14.1、Rust stable と OS に対応するビルド環境を準備します。Windows は MSVC と WebView2、macOS は Xcode Command Line Tools、Ubuntu 24.04 は `build-essential libwebkit2gtk-4.1-dev libayatana-appindicator3-dev librsvg2-dev patchelf dpkg-dev` を使います。

```sh
cd playground
npm ci
BASE_PATH='' npm run build
npm run icons
cd src-tauri
cargo build --release --locked
cargo test --release --locked
cd ../..
```

Windows では Git Bash で実行します。起動ファイルは `playground/src-tauri/target/release/charless-desktop`（Windows は `.exe` 付き）です。GUI はビルド済みの静的ファイルを読み込むので、画面を変更したら再ビルドしてください。

- Ubuntu では `bash desktop/linux.sh`、Apple Silicon Mac では `bash desktop/macos.sh` で `dist/` にインストーラーと SHA-256 を出力します。引数に `1.1.0` などの版を指定できます。
- Windows は Windows で作った GUI を `dist/Charless.exe` として、[CI と同じ署名確認](../.github/workflows/desktop.yml) を行った Microsoft WebView2 ブートストラッパーを `dist/WebView2Setup.exe` として Linux のビルド環境へ渡します。

### Windows セットアップの作成

Ubuntu x86-64 で、初回のみ次のツールをインストールします。

```sh
sudo apt-get install python3 make gcc binutils gcc-mingw-w64-x86-64 fasm libc6-i386 nsis curl unzip
```

リポジトリ直下で実行します。`make test` は Linux 版をビルドしてテストします。構文検査、命令一覧、整形、対話実行のテストは Python 3 の標準ライブラリを使います。整形のテストには Git も必要です。Windows のインストールテストでは `python`、Linux・macOS では `python3` を使います。

```sh
make test
CHARLESS_GUI=1 make windows-setup
```

[ビルドスクリプト](../windows/build.sh) は [FASM](https://github.com/tgrysztar/fasm) のソースを取得し、固定した SHA-256 と照合してから Windows 用アセンブラをビルドします。[NSIS](https://nsis.sourceforge.io/) が [setup.nsi](../windows/setup.nsi) を使い、次の 2 ファイルを作成します。

- `dist/Charless-Setup.exe` — エディタ、コンパイラ、アセンブラ、各ライセンスを含むインストーラー
- `dist/Charless-Setup.exe.sha256` — セットアップの SHA-256

`CHARLESS_GUI=1` を省くと CLI 単体のセットアップを生成します。Windows でのインストールと削除は [インストール手順](install.md#windows-x64) を参照してください。

## 公開条件

開発中の変更は [リリースノートの下書き](../releases/unreleased.md) に記録し、公開時に対象バージョンのノートに取り込みます。 GitHub Releases 上でもドキュメントに移動できるように、公開用ノートへ取り込むときは相対リンクを公開するタグを指す絶対 URL（例: `https://github.com/Saku0512/Charless-cli/blob/v1.1.0/docs/install.md`）に変更します。

[Native builds](../.github/workflows/native.yml) は PR と手動実行では公開しません。公開方法は次のいずれかです。

| 種類 | 操作 | 結果 |
| --- | --- | --- |
| 正式版（新規タグ） | `releases/vX.Y.Z.md` を新規追加し、`main` への push の最終コミットの件名を正確に `release: vX.Y.Z` にする | テストしたコミットにタグを作成して公開。既存の正式版より新しい版だけ Latest にする |
| 正式版（既存のコミットを指定） | リリースするコミットに `vX.Y.Z` タグを付けて push | 指定タグを確認して公開。既存の正式版より新しい版だけ Latest にする |
| RC | `releases/vX.Y.Z-rc.N.md` を新規追加して `main` にマージ | プレリリースとして公開。Latest は変更しない |

新規ノートは `main` への 1 回の push につき 1 件です。push の前後のコミットのツリーを比較するので、複数コミットの push でも途中で追加されたノートを検出します。既存ノートの編集だけ、または push の途中で追加・削除されたノートでは公開されません。ブランチの新規作成時は過去のノートを再公開しないよう自動検出を行いません。force push などで push 前のコミットが取得できない場合は処理を中止します。ノートには「未署名」と「Code signing policy」の両方が必要です。タグから直接公開する場合、ノートがなければ未署名の注意書きと自動生成した変更一覧を使います。

`X`、`Y`、`Z` は先頭に余計なゼロのない 0〜65535 の整数、`N` は 1 以上の整数です。`v1.0.0` の Windows の数値ファイルバージョンは `1.0.0.0`、製品表示と CLI の版は `1.0.0` です。RC は製品表示と CLI の版に `1.0.0-rc.1` のような識別子を付けます。

[共通のバージョン供給スクリプト](../scripts/version.sh) はリリースタグ・`CHARLESS_STABLE`・`CHARLESS_RC` を検証し、CLI とインストーラーへ同じ版を渡します。版指定のない開発ビルドは `0.0.0-dev` です。Windows の数値ファイルバージョンは開発版では `0.0.0.0`、RC では対応する正式版の4成分と同じですが、製品表示の接尾辞で区別します。Debian のパッケージ版では RC を `~rc.N`、開発版を `~dev` と表記し、正式版より前に並べます。macOS のパッケージ版には識別子も含め、アプリの数値版（Info.plist）は3成分を使用します。

ソースから版を指定してビルドする場合は `make CHARLESS_VERSION=1.1.0-rc.1` のように指定します。別の版で再ビルドしても組み込まれた値は更新されます。タグ情報と版指定が矛盾する場合はビルドに失敗します。リリース操作自体はこの指定では行われません。タグのないソースアーカイブの既定値は開発版です。

## 共通の受け入れ確認

同じ [受け入れベクトル](../tests/acceptance_cases.json)（ソース・標準入力・期待する標準出力・数値診断）を CLI と実ブラウザで検証します。`make test` と `make test-vm`、Windows のインストール後テスト、Playground の `npm test` に含まれます。配布済み CLI だけを検証する場合は `python3 tests/test_acceptance.py /path/to/63 --native` を実行します（VM 専用版では `--native` を付けません）。GUI は入力が不足すると待機するため、共通の異常系には実際にエラーとなる入力を与え、EOF の扱いは各環境で別々に検証します。

リリース候補の実 Tauri アプリでは、ファイル選択ダイアログを経由して同じ `.63` ファイルを開き、同じ標準入力で実行したときの表示・数値診断をベクトルと照合します。次の保存操作も、一時ディレクトリ内のテスト用ファイルで画面と実際のファイル内容の両方を確認します。

1. ファイルを開いて編集し、通常保存を続けて2回実行する。両方とも保存結果とエディタの未保存状態を確認する。
2. エディタで編集後、別のプロセスで同じファイルの内容を変更する。通常保存が拒否され、外部の変更と未保存の編集が残ることを確認する。
3. 「名前を付けて保存」を開いてキャンセルし、元のファイルと未保存の編集が残ることを確認する。再度開いて別のファイルへ保存し、編集内容を復旧する。
4. 開いたファイルを同じ内容の別ファイルで置き換え、編集後の通常保存が拒否されることを確認する。
5. 未保存の状態でファイルを開く操作を行い、破棄確認のキャンセル、破棄確認後のファイル選択のキャンセルの双方で編集が残ることを確認する。
6. 未保存の編集がある状態で、デスクトップの右クリック、再読み込み・戻るショートカット、ファイルや URL のドロップで画面が置き換わらないことを確認する。通常の終了確認はキャンセル・確定の双方を確認する。

実行したコミット、OS・WebView、テスト結果、手動確認できていない環境・操作は [Issue #38](https://github.com/Saku0512/Charless-cli/issues/38) に記録します。

## 検証と公開

1. Windows x64、Ubuntu amd64・arm64、macOS arm64 の [4 種類のインストーラー](../README.md#デスクトップ版開発版) を作成します。各 OS でインストールし、CLI のヒープ操作と GUI 内の `Hello, World!` の実行を確認します。
2. Windows で SHA-256、製品情報、バッチ経由のインストール、不正なハッシュの拒否、再インストール、コンパイル、実行、削除を確認します。
3. テストを通過したインストーラー 4 件と SHA-256 ファイル 4 件を同じワークフローから取得し、ハッシュを照合します。新規の正式版・RC ではテスト済みコミットを指すタグを新規作成します。8 件のファイルを GitHub Releases の下書きに添付します。公開前後に全 8 件を再取得し、テスト済みファイルとバイト単位で比較します。既存タグからの公開も含め、注釈付きタグは参照をたどってコミットを取得し、下書き作成前・公開直前・公開直後にテスト済みコミットと一致することを確認します。
4. 正式版では [Latest](https://github.com/Saku0512/Charless-cli/releases/latest) とタグの指すコミットを確認します。`install.bat` は Latest から取得します。

正式版と RC の公開ジョブはタグに関係なく直列実行します。GitHub Actions の [`queue: max`](https://docs.github.com/en/actions/how-tos/write-workflows/choose-when-workflows-run/control-workflow-concurrency) を使い、待機中の公開を新しいジョブで置き換えません（待機上限は 100 件。超過するジョブはキャンセルされるので、Actions の結果を確認して再実行してください）。テストの終了順に関係なく、公開直前に全ページの既存正式版を取得し、3 成分を数値で比較します。プレリリースと下書きは比較対象外です。既存の正式版より新しい版だけを Latest に指定し、古い版は過去版として公開します（`--latest=false`）。取得に失敗した場合や既存の正式版に比較できないタグがある場合は公開を中止します。Latest が最大の正式版を指す状態を維持する仕組みであり、手動操作や旧版ワークフローなどによる公開・Latest の変更はこの直列実行の対象外です。RC は Latest を変更しません。

同名のリリースや下書きは上書きせず、新規タグの作成時に他の操作が同名タグを先に作成した場合も中止します。途中で失敗した場合はタグや下書きが残ることがあるので、ログと参照先・添付ファイルを確認してください。タグ照合と公開は GitHub API 上の別々の操作です。その間のタグ書き換え・削除も防ぐには、リポジトリのルールセットでリリース用タグの更新・削除を禁止してください。公開後の照合に失敗しても自動では取り下げません。
