# A public release must be Authenticode-signed by the configured publisher.
param(
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Publisher
)
$ErrorActionPreference = 'Stop'
$file = Get-Item -LiteralPath $Installer
$sig = Get-AuthenticodeSignature -LiteralPath $file.FullName
if ($sig.Status -ne 'Valid' -or $sig.SignatureType -ne 'Authenticode') {
    throw "No trusted embedded Authenticode signature ($($sig.Status))"
}
if ($sig.SignerCertificate.Subject -cne $Publisher) {
    throw 'Unexpected Windows publisher'
}
if (!$sig.TimeStamperCertificate) { throw 'Missing signing timestamp' }
$hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText("$($file.FullName).sha256", "$hash  $($file.Name)" + [char]10,
                        [Text.Encoding]::ASCII)
