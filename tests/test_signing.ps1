# Exercise rejection with the actual unsigned setup and a disposable test
# signature. No test key is trusted, exported or included in build artifacts.
$ErrorActionPreference = 'Stop'
$setup = (Resolve-Path "$PSScriptRoot\..\dist\Charless-Setup.exe").Path
$copy = Join-Path $env:RUNNER_TEMP 'test-signature.exe'
function Assert-Rejected([string]$path) {
    try {
        & "$PSScriptRoot\..\windows\verify-release.ps1" -Installer $path -Publisher 'CN=Charless CI test'
    } catch {
        if ($_.Exception.Message -like 'No trusted embedded Authenticode signature*') { return }
        throw
    }
    throw 'A non-production installer passed the release gate'
}
Assert-Rejected $setup
Copy-Item -LiteralPath $setup -Destination $copy
$cert = New-SelfSignedCertificate -Subject 'CN=Charless CI test' -Type CodeSigningCert -CertStoreLocation Cert:\CurrentUser\My
try {
    $null = Set-AuthenticodeSignature -FilePath $copy -Certificate $cert -HashAlgorithm SHA256
    $sig = Get-AuthenticodeSignature -LiteralPath $copy
    if ($sig.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw 'Missing test signature' }
    Assert-Rejected $copy
} finally {
    Remove-Item -LiteralPath $copy -Force
    Remove-Item -LiteralPath "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey
}
