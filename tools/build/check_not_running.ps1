# Stops a build while the w+ it would overwrite is running.
# Windows keeps a running program's files locked: the build used to replace the plugin DLLs
# and then fail to link wplus.exe, so the old program met plugins of a newer API version and
# loaded none of them. The file is only opened, never changed.
param([Parameter(Mandatory = $true)][string]$Path)

if (-not (Test-Path -LiteralPath $Path)) { exit 0 }
try {
    $stream = [System.IO.File]::Open($Path, 'Open', 'ReadWrite', 'None')
    $stream.Close()
    exit 0
} catch {
    Write-Host "error: $Path is in use (w+ is running). Close w+ and build again; otherwise its plugins would be replaced while the program stays old."
    exit 1
}
