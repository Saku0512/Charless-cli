# Windows 版のリリース手順

[Native builds](../.github/workflows/native.yml) で NSIS セットアップを作成します。署名対象は外側の `Charless-Setup.exe` です。同梱のコンパイラや生成したプログラムは個別に署名しません。

## SignPath Foundation への申請前

[申請フォーム](https://signpath.org/apply) と [利用条件](https://signpath.org/terms.html) を確認します。次の情報を準備してください。

- プロジェクトは [Saku0512/Charless-cli](https://github.com/Saku0512/Charless-cli) です。数字で記述した `.63` ファイルから Windows x64 と Linux x86-64 向けの実行ファイルを生成します。
- [MIT License](../LICENSE) と [Code signing policy](code-signing.md) を公開し、担当者、GitHub の多要素認証、外部からの変更のレビュー体制を確認します。SignPath のアカウント作成時も多要素認証を有効にします。
- 署名対象と同じ形式の Windows セットアップを配布した実績と、そのダウンロードページの URL を用意します。過去の Debian パッケージや一時的な Actions 成果物だけでこの条件を満たすとは限りません。実績がない場合は、申請前に財団へ取り扱いを確認します。
- 同梱する [flat assembler のライセンス](https://github.com/tgrysztar/fasm/blob/225ce90e81e69877ab42505f7713e3d3fd531d42/LICENSE.TXT) は原文を維持します。独自条項を含むため、全コンポーネントのライセンス要件への適合を財団に確認します。FASM 単体を署名申請に含めません。

承認後は [Code signing policy](code-signing.md) と README の申請状況を更新します。財団からの承認前に署名提供を受けていると表示しないでください。

## 初回の設定

[SignPath の GitHub 連携](https://docs.signpath.io/trusted-build-systems/github) を対象リポジトリに設定し、信頼されたコード署名証明書とタイムスタンプを使う署名ポリシーを用意します。署名を許可するワークフローとブランチ・タグを制限してください。成果物 `Charless-Setup` の ZIP 直下にある `Charless-Setup.exe` を Authenticode で署名し、同じ名前と階層で返すように設定します。同梱の `.sha256` は署名後に作り直します。

[Artifact Configuration](../windows/signpath.xml) を SignPath の対象プロジェクトに既定の構成として登録します。ZIP 直下の `Charless-Setup.exe` だけを署名し、製品名 `Charless`、元のファイル名、製品バージョンとファイルバージョンを照合します。`version` は Actions が渡す必須パラメーターです。[バージョンの変換](../windows/version.sh) では `v1.2.3` を `1.2.3.0` に変換します。各桁は 0〜65535 で、タグのない検証用ビルドは `0.0.0.0` です。

署名ポリシーではすべての申請に人による承認を必須とし、CI 用トークンには申請権限のみを付与します。承認者は対象リポジトリ、コミット、ワークフロー、テスト結果、ファイル名、バージョンを確認します。CI は最大 1 時間、完了を待ちます。

GitHub の **Settings → Secrets and variables → Actions** に次の値を登録します。API トークンをリポジトリやログに書かないでください。

| 種別 | 名前 | 内容 |
| --- | --- | --- |
| Secret | `SIGNPATH_API_TOKEN` | 署名を申請できる CI 用トークン |
| Variable | `SIGNPATH_ORGANIZATION_ID` | 組織 ID |
| Variable | `SIGNPATH_PROJECT_SLUG` | プロジェクトのスラッグ |
| Variable | `SIGNPATH_SIGNING_POLICY_SLUG` | 本番用署名ポリシーのスラッグ |
| Variable | `WINDOWS_PUBLISHER` | 事前に確認した署名証明書の Subject 全文。Windows の `SignerCertificate.Subject` と大文字・小文字を含めて一致させる |

## 公開前の確認

1. PR の `build` と `windows` が成功したことを確認します。公開処理は GitHub CLI をテスト用の関数に置き換えて検証します。PR では本番署名とリリースを実行しません。
2. マージ後、Actions の **Native builds → Run workflow** で `main` を選び、`verify_signing` をオンにして実行します。署名担当者が申請内容を確認して手動で承認します。
3. `sign` の成功と `Charless-Signed` の生成を確認します。署名設定の不足、信頼できない署名、発行元の不一致、タイムスタンプの欠落、インストール試験の失敗があると処理は停止します。手動実行ではタグもリリースも作りません。

## 未署名のリリース候補（RC）

`releases/vX.Y.Z-rc.N.md` の新規追加は RC の公開依頼です。`N` は 1 以上の整数です。ノートに「未署名」の表示と Code signing policy へのリンクを含めます。1 回のマージで追加できる RC は 1 件です。既存ノートの編集だけでは公開されません。

PR では公開しません。`main` への push で、直前の親コミットとの差分に新規ノートがあり、Linux・Windows テストが成功した場合に限り、テスト済みの実行ファイルと SHA-256 を下書きから再取得し、照合後にプレリリースとして公開します。タグはテストしたコミットに作成し、既存タグとリリースは上書きしません。Latest には指定せず、正式版の署名工程と `install.bat` は変更しません。

RC の製品バージョンとインストール一覧には `1.0.0-rc.1` のように表示し、Windows の数値バージョンには `1.0.0.0` を使用します。

## 正式版の公開時の動作

リリースするコミットに `v1.0.0` 形式のタグを付けて push すると、ビルド、署名、テストを再実行します。成功後に [公開スクリプト](../scripts/publish.sh) が `Charless-Setup.exe` と `Charless-Setup.exe.sha256` を下書きに添付し、両方を再取得してバイト単位で照合します。一致した場合に公開し、公開後にも再取得して照合します。リリースノートにはそのタグの Code signing policy へのリンクを自動で挿入します。

同じタグの既存リリースや下書きは上書きしません。公開前の照合に失敗した場合は、残った下書きと実行ログを確認し、原因を解消してから失敗した下書きを整理して再実行してください。公開後の照合に失敗した場合は自動的には取り下げないため、配布状況を確認してください。
