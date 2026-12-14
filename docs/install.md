# インストール・更新・削除

[Windows x64](#windows-x64) · [Linux x86-64](#linux-x86-64) · [インストール後の動作確認](../README.md#hello-world)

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

- 更新するには新しいセットアップを実行します。
- 削除するには Windows の「インストールされているアプリ」で Charless をアンインストールします。

## Linux x86-64

curl、tar、make、GCC、binutils、awk、標準の開発用ヘッダーが必要です。GCC はインストール後も生成したプログラムのリンクに使います。

### バージョンと配置先を指定する

[install.sh](../install.sh) はソースを取得してビルドします。既定の設定でインストールする手順は [README](../README.md#linux-x86-64) にあります。

| 環境変数 | 既定値 | 指定できるもの |
| --- | --- | --- |
| `CHARLESS_REF` | `refs/heads/main` | タグ、ブランチの参照名、コミット SHA |
| `CHARLESS_PREFIX` | `$HOME/.local` | `bin/63` と `share/licenses/Charless/LICENSE` を配置する親ディレクトリ |

例えば、`v1.0.0` を `$HOME/charless` にインストールするには、次のコマンドを使います。

```sh
curl -fsSL https://raw.githubusercontent.com/Saku0512/Charless-cli/v1.0.0/install.sh -o install.sh &&
  CHARLESS_REF=v1.0.0 CHARLESS_PREFIX="$HOME/charless" sh install.sh
export PATH="$HOME/charless/bin:$PATH"
```

`export` の効果は現在のシェルとそこから起動したプロセスに限られます。スクリプトはシェルの設定ファイルを変更しません。

### 更新と削除

更新するには、同じ配置先を指定してスクリプトを再実行します。削除するには、次の 2 ファイルを削除してください。`CHARLESS_PREFIX` を変更した場合は `~/.local` をそのパスに読み替えます。

- `~/.local/bin/63`
- `~/.local/share/licenses/Charless/LICENSE`

過去の `.deb` ファイルについては [旧 Debian パッケージの署名確認](debian-signatures.md) を参照してください。
