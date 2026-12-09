# Creates the self-signed code signing certificate for w+ releases, until a purchased
# certificate is available. Run once per Windows user account that builds releases:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\create-selfsigned-cert.ps1
#
# The certificate goes into the user's store (Cert:\CurrentUser\My); its public part is also
# written to build\release\wplus-codesigning.cer. Other computers trust w+'s signature only after
# importing that file into "Trusted Root Certification Authorities" and "Trusted Publishers";
# a self-signed certificate does not remove the SmartScreen warning for other users.
# An X.509 certificate always has an end date. 9999-12-31 (RFC 5280's "no well-defined expiration
# date") cannot be used: signtool's expiry filter rejects such a certificate. 100 years instead.
param(
    [string]$Name = 'Patrick Baumgartner',
    [string]$Locality = 'Heidelberg',
    [string]$Export = (Join-Path $PSScriptRoot '..\..\build\release\wplus-codesigning.cer')
)
$ErrorActionPreference = 'Stop'

$subject = "CN=$Name, L=$Locality"
$existing = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
    Where-Object { $_.Subject -eq $subject -and $_.NotAfter.Year -lt 9999 -and $_.HasPrivateKey }
if ($existing) {
    $cert = $existing | Sort-Object NotAfter -Descending | Select-Object -First 1
    Write-Host "A code signing certificate for '$subject' exists already: $($cert.Thumbprint)"
} else {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
        -FriendlyName 'w+ code signing (self-signed)' `
        -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 `
        -CertStoreLocation Cert:\CurrentUser\My `
        -NotAfter (Get-Date).AddYears(100)
    Write-Host "Created '$subject': $($cert.Thumbprint), valid until $($cert.NotAfter)"
}
$folder = Split-Path -Parent $Export
New-Item -ItemType Directory -Force -Path $folder | Out-Null
Export-Certificate -Cert $cert -FilePath $Export | Out-Null
Write-Host "Public certificate: $((Resolve-Path $Export).Path)"
