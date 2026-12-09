# Signs w+'s own program files in a Release build folder: wplus.exe, our DLLs and the
# bundled plugins. Qt's and Microsoft's DLLs are left as their makers ship them.
# Uses the newest code signing certificate of the subject in Cert:\CurrentUser\My
# (tools\release\create-selfsigned-cert.ps1 makes a self-signed one). Without a certificate the
# files stay unsigned and the script only warns, so a release build still works.
# No timestamp server is contacted: the self-signed certificate does not expire. With a
# purchased certificate add a timestamp (signtool /tr <server> /td SHA256).
# -PluginsOnly: $Directory is a plugins folder (the optional plugins): signs every
# wplus_*.dll in it and its subfolders; their third-party DLLs stay as shipped.
param(
    [Parameter(Mandatory = $true)][string]$Directory,
    [string]$Subject = 'CN=Patrick Baumgartner',
    [switch]$PluginsOnly
)
$ErrorActionPreference = 'Stop'

$cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
    Where-Object { $_.Subject -like "$Subject*" -and $_.HasPrivateKey } |
    Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) {
    Write-Warning "No code signing certificate for '$Subject': the files stay unsigned (see tools\release\create-selfsigned-cert.ps1)."
    exit 0
}
$signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin\*\x64\signtool.exe' -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $signtool) {
    Write-Error 'signtool.exe not found (Windows SDK).'
}

$files = @()
if ($PluginsOnly) {
    $files = @(Get-ChildItem $Directory -Recurse -Filter 'wplus_*.dll' | ForEach-Object { $_.FullName })
    if ($files.Count -eq 0) { Write-Host "No plugin DLLs to sign in $Directory"; exit 0 }
} else {
    foreach ($name in 'wplus.exe', 'wplus_core.dll', 'wplus_editor.dll', 'wplus_spelling.dll') {
        $path = Join-Path $Directory $name
        if (-not (Test-Path $path)) { Write-Error "Missing: $path" }
        $files += $path
    }
    $files += (Get-ChildItem (Join-Path $Directory 'plugins') -Filter 'wplus_*.dll').FullName
}

Write-Host "Signing $($files.Count) files with '$($cert.Subject)' ($($cert.Thumbprint))"
& $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint /d 'w+' @files
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
