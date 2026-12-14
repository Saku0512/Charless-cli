# Windows 版のリリース手順

[Native builds](../.github/workflows/native.yml) で NSIS セットアップを作成します。署名対象は外側の `Charless-Setup.exe` です。同梱のコンパイラや生成したプログラムは個別に署名しません。

## 初回の設定

[SignPath の GitHub 連携](https://docs.signpath.io/trusted-build-systems/github) を対象リポジトリに設定し、信頼されたコード署名証明書とタイムスタンプを使う署名ポリシーを用意します。署名を許可するワークフローとブランチ・タグを制限してください。成果物 `Charless-Setup` の ZIP 直下にある `Charless-Setup.exe` を Authenticode で署名し、同じ名前と階層で返すように設定します。同梱の `.sha256` は署名後に作り直します。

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
2. マージ後、Actions の **Native builds → Run workflow** で `main` を選び、`verify_signing` をオンにして実行します。署名ポリシーで承認が必要な場合は申請内容を確認してください。
3. `sign` の成功と `Charless-Signed` の生成を確認します。署名設定の不足、信頼できない署名、発行元の不一致、タイムスタンプの欠落、インストール試験の失敗があると処理は停止します。手動実行ではタグもリリースも作りません。

## 公開時の動作

リリースするコミットに `v1.0.0` 形式のタグを付けて push すると、ビルド、署名、テストを再実行します。成功後に [公開スクリプト](../scripts/publish.sh) が `Charless-Setup.exe` と `Charless-Setup.exe.sha256` を下書きに添付し、両方を再取得してバイト単位で照合します。一致した場合に公開し、公開後にも再取得して照合します。

同じタグの既存リリースや下書きは上書きしません。公開前の照合に失敗した場合は、残った下書きと実行ログを確認し、原因を解消してから失敗した下書きを整理して再実行してください。公開後の照合に失敗した場合は自動的には取り下げないため、配布状況を確認してください。
