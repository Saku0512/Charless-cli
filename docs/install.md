# インストール・更新・削除

[Windows x64](#windows-x64) · [Linux x86-64](#linux-x86-64) · [インストール後の動作確認](../README.md#hello-world)

## デスクトップ版（開発版）

[Native builds](https://github.com/Saku0512/Charless-cli/actions/workflows/native.yml) で対象のコミットの成功した実行を開き、GitHub にログインして **Artifacts** から自分の OS の ZIP をダウンロードし、展開します。Windows は `Charless-Setup`、Linux は `Charless-linux-amd64` または `Charless-linux-arm64`、Mac は `Charless-macos-arm64` を選びます。v1.0.0 の Windows インストーラーは CLI のみです。

インストーラーは未署名です。配布元を確認し、同梱の `.sha256` と照合してください。OS が警告を表示したりインストールを制限したりすることがあります。

起動後は `.63` ファイルを新規作成・編集し、実行ボタンで動かせます。エディタは Web 版と同じ VM を内蔵しており、実行中に通信は不要です。ファイルは UTF-8 で最大 1 MiB です。

| 操作 | Windows・Linux | macOS |
| --- | --- | --- |
| 新規作成・開く | Ctrl+N・Ctrl+O | ⌘N・⌘O |
| 保存・名前を付けて保存 | Ctrl+S・Ctrl+Shift+S | ⌘S・⌘Shift+S |
| 実行・入力を送信 | Ctrl+Enter | ⌘Enter |
| 停止 | Esc | Esc |

### Windows のデスクトップ版

展開したフォルダーで下記 [Windows の照合手順](#セットアップでインストールする) の手順 2 を実行します。スタートメニューの「Charless」から GUI を、新しく開いた PowerShell から `63.exe 72 '001.63'` を使えます。WebView2 がない場合はセットアップ中に Microsoft から取得するため、インターネット接続が必要です。更新・削除は [Windows の手順](#配置先と更新削除) で両方に適用されます。

### Ubuntu 24.04（amd64・arm64）

展開したフォルダーで実行します。APT が WebKitGTK などの依存パッケージを解決します。

```sh
pkg="Charless-linux-$(dpkg --print-architecture).deb"
sha256sum -c "$pkg.sha256" && sudo apt install "./$pkg"
```

アプリ一覧の「Charless」または `/usr/bin/charless` から起動します。CLI は `/usr/bin/63` です。過去に `install.sh` を使った場合は `command -v 63` でどちらが優先されるか確認してください。新しい版の導入も同じ手順です。`sudo apt remove charless` で両方を削除できます。

### macOS（Apple Silicon）

展開したフォルダーで次のコマンドを実行します。`OK` と表示されたら `Charless-macos-arm64.pkg` を開いてインストールします。管理者権限が必要です。初回は既存の `/usr/local/bin/63` や `/Applications/Charless.app` があると上書きを避けるためインストールを中止します。Developer ID 署名・公証はありません。

```sh
shasum -a 256 -c Charless-macos-arm64.pkg.sha256
```

「アプリケーション」の `Charless.app` から起動します。CLI は `/usr/local/bin/63` です。更新時は新しいパッケージを実行します。削除時はアプリを終了し、`/Applications/Charless.app` をゴミ箱に移動します。`pkgutil --files com.saku0512.charless.installer` で配置先を確認し、CLI がこのパッケージのものである場合のみ `sudo rm /usr/local/bin/63` を実行してから `sudo pkgutil --forget com.saku0512.charless.installer` で記録を削除します。

Windows x64・Linux amd64 の開発版CLIでは、インストール後に `63 61 001.63`（PowerShell: `63.exe 61 '001.63'`）でアセンブリの出力を試せます。Linux arm64・macOS の VM 専用版では非対応です。[出力ファイルの指定方法](usage.md#出力ファイルを指定する)を参照してください。

## インストール後のヘルプとバージョン

開発版・v1.1.0 以降は `63 68` と `63 76`（PowerShell: `63.exe 68`、`63.exe 76`）で対応機能とバージョンを確認できます。正式版は `Charless 1.1.0`、RC は `Charless 1.1.0-rc.1` のように表示し、開発版は `Charless 0.0.0-dev` と表示します。Git やネットワークには接続しません。

同じ4配布環境で `63 74 001.63`（PowerShell: `63.exe 74 '001.63'`）を実行してCLIデバッグを利用できます。[操作方法](vm.md#cli-デバッグ63-74)。

## Windows x64

管理者権限、WSL、GCC、winget は不要です。インストーラーとコンパイラは Windows 上で直接動作します。

**正式版と RC 版はいずれも未署名です。** Windows が発行元を確認できず、警告を表示する場合があります。SHA-256 の照合で確認できるのは配布ファイルとの一致です。発行元の証明にはなりません。[Code signing policy](code-signing.md) も参照してください。

### セットアップでインストールする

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

照合に失敗した場合はセットアップを実行せず、両方のファイルが同じリリースのものかを確認してください。

### コマンドプロンプトからインストールする

```bat
curl.exe -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/main/install.bat -o install.bat && call install.bat
```

[install.bat](../install.bat) は最新の正式版のセットアップと SHA-256 ファイルを取得し、照合に成功すると未署名であることを表示してサイレントインストールします。RC 版は取得しません。照合済みのセットアップを手元でサイレント実行する場合は `Charless-Setup.exe /S` を使います。

### 配置先と更新・削除

セットアップは `%LOCALAPPDATA%\Programs\Charless` に `63.exe` と `fasm.exe` を配置し、ユーザーの `PATH` にそのディレクトリを追加します。両方のライセンスは同じ場所の `LICENSE.txt` と `FASM-LICENSE.txt` に保存されます。インストール後はターミナルを開き直してください。

- 更新するには Charless と CLI を終了し、新しいセットアップを実行します。
- 新規インストール先（`/D=` で指定したフォルダーを含む）に既存の同名ファイルや同名のスタートメニューのショートカットがある場合、セットアップは上書きせずに中止します。既存のインストール登録やショートカットの配置先が一致しない場合も中止します。インストール先とスタートメニューの配置先には通常のローカルドライブ上のフォルダーを使用してください。途中のフォルダーを含め、ジャンクションやシンボリックリンクなどの再解析ポイントを経由する場合は中止します。PATH 内で別の場所に展開される可能性があるため、新規インストール先・更新先に `%` を含むフォルダーも指定できません。以前そのような場所にインストールした場合は削除してから別の場所にインストールしてください。登録が失われた古いインストールは、同名ファイルの所有を判断できないため自動では削除・更新しません。ファイルとショートカットの内容を確認し、必要なデータを退避してから手動で整理してください。
- ソースから CLI のみをビルドした場合は `Charless-CLI-Setup.exe` と `Charless-CLI-Setup.exe.sha256` が生成されます。正式版の `Charless-Setup.exe` とは別のファイルです。両者は同じインストール先と PATH を共有し、CLI のみのセットアップに切り替えるとエディタとスタートメニューのショートカットが削除されます。
- 削除するには Windows の「インストールされているアプリ」で Charless をアンインストールします。実行中のエディタや CLI などのファイルを削除できない場合は、再試行できるように登録と PATH が残ります。Charless と CLI を終了してからアンインストールを再実行してください。セットアップとアンインストールは、同じユーザーによる同時実行を（別の Windows セッションでも）拒否し、処理前に配置先を確認します。以前のバージョンのセットアップや他の外部プロセスとの完全な排他は保証しません。処理中は配置先や登録、ショートカットを変更しないでください。

## Linux x86-64

curl、tar、make、Bash、GCC、binutils、awk、標準の開発用ヘッダーが必要です。GCC はインストール後も生成したプログラムのリンクに使います。

### バージョンと配置先を指定する

[install.sh](../install.sh) はソースを取得してビルドします。既定の設定でインストールする手順は [README](../README.md#linux-x86-64) にあります。

| 環境変数 | 既定値 | 指定できるもの |
| --- | --- | --- |
| `CHARLESS_REF` | `refs/heads/main` | タグ（`vX.Y.Z`・`refs/tags/vX.Y.Z`・RC）、ブランチの参照名、コミット SHA |
| `CHARLESS_PREFIX` | `$HOME/.local` | `bin/63` と `share/licenses/Charless/LICENSE` を配置する親ディレクトリ |

バージョン表示に対応したソースでは、タグを指定したビルドにその版を組み込みます。ブランチや SHA からのビルドは `0.0.0-dev` と表示します。短い `vX.Y.Z` または `vX.Y.Z-rc.N` はタグとして解決し、同名のブランチは `refs/heads/...` で指定します。その他の短いブランチ名はそのまま扱います。

例えば、`v1.0.0` を `$HOME/charless` にインストールするには、次のコマンドを使います。

```sh
curl -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/v1.0.0/install.sh -o install.sh &&
  CHARLESS_REF=v1.0.0 CHARLESS_PREFIX="$HOME/charless" sh install.sh
export PATH="$HOME/charless/bin:$PATH"
```

`export` の効果は現在のシェルとそこから起動したプロセスに限られます。スクリプトはシェルの設定ファイルを変更しません。

### 更新と削除

更新するには、同じ配置先を指定してスクリプトを再実行します。インストール先のファイル名がディレクトリやシンボリックリンクなどで使用されている場合は、他のデータを上書きしないよう中止します。削除するには、次の 2 ファイルを削除してください。`CHARLESS_PREFIX` を変更した場合は `~/.local` をそのパスに読み替えます。

- `~/.local/bin/63`
- `~/.local/share/licenses/Charless/LICENSE`

過去の `.deb` ファイルについては [旧 Debian パッケージの署名確認](debian-signatures.md) を参照してください。
