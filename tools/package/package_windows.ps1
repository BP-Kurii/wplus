# Builds the Windows release of w+ and packs it:
#   dist\wplus\                  the program folder (wplus.exe, its DLLs, plugins, qt, dictionaries, schemas)
#   dist\<name>.zip              the same folder as a ZIP (top folder "wplus")
#   dist\<plugins name>.zip      with -Plugins: the optional plugins of plugins-extra\ (top folder "wplus",
#                                so it unpacks over the program folder into wplus\plugins\<plugin>)
# What goes in is what the install rules of the component "Runtime" install, so new files are packed
# as soon as they have an install rule. Every folder of plugins-extra\ with a CMakeLists.txt is an
# optional plugin; its install rules (component Runtime, destination "<plugin>") give its files.
# Only what the program needs: a check refuses tests, test data, headers, import libraries, PDBs, logs.
# The Visual C++ runtime DLLs are put next to the program, so it also runs on computers
# without the redistributable.
#
#   powershell -ExecutionPolicy Bypass -File tools\package\package_windows.ps1 [-NoBuild] [-Release] [-Plugins] [-Sign] [-InstallTo C:\Tools\wplus]
#
# -NoBuild    pack what is built already (build\windows, configuration Release)
# -Release    name the ZIPs wplus-<version>-build<n>-windows-x64.zip / wplus-plugins-<version>-build<n>-windows-x64.zip
#             (version from CMakeLists.txt, number from build-number.txt) instead of wplus-windows.zip
# -Plugins    also build and pack the optional plugins (build\release-plugins-windows\<plugin>)
# -Sign       sign the optional plugins' own DLLs (tools\release\sign.ps1; w+ itself is signed by create_release.bat)
# -InstallTo  also copy the program folder there; an existing folder is replaced
param(
    [switch]$NoBuild,
    [switch]$Release,
    [switch]$Plugins,
    [switch]$Sign,
    [string]$InstallTo = ""
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$build = Join-Path $root "build\windows"
$dist = Join-Path $root "dist"
$tar = Join-Path $env:SystemRoot "System32\tar.exe" # bsdtar: ZIPs with "/" in the names

# CMake: on PATH, else the copy that comes with Visual Studio.
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -property installationPath } else { "" }
if (-not $cmake -and $vs) {
    $candidate = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (Test-Path $candidate) { $cmake = $candidate }
}
if (-not $cmake) { throw "cmake not found (install it or Visual Studio's CMake tools)" }

function Get-CacheValue([string]$name) {
    $line = Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern "^$name(:[A-Z]+)?=" | Select-Object -First 1
    if ($line) { return ($line.Line -split "=", 2)[1] } else { return "" }
}

# Files that never belong in a user package (tests, test data, developer files, debug files).
function Assert-OnlyRuntimeFiles([string]$folder) {
    $bad = Get-ChildItem $folder -Recurse -Force | Where-Object {
        ($_.Name -like "tst_*") -or ($_.Name -like "fake_claude*") -or ($_.Name -like "wplus_embed*") -or
        ($_.Name -like "editor_demo*") -or ($_.Name -like "*SamplePlugin*") -or
        ($_.Extension -in ".pdb", ".ilk", ".lib", ".exp", ".a", ".h", ".hpp", ".cmake", ".log", ".obj") -or
        ($_.Extension -eq ".ts" -and -not ($_.Name -like "wplus_*.ts" -and $_.Directory.Name -eq "translations")) -or
        ($_.PSIsContainer -and $_.Name -in "include", "cmake", "tests", "assets-test", "examples", "CMakeFiles")
    }
    if ($bad) {
        $bad | ForEach-Object { Write-Host "  not for users: $($_.FullName.Substring($folder.Length + 1))" }
        throw "the package would contain files that are not for users (see above): fix the install rules"
    }
}

function New-Zip([string]$from, [string]$folderName, [string]$zip) {
    Remove-Item $zip -Force -ErrorAction SilentlyContinue
    & $tar -a -c -f $zip -C $from $folderName
    if ($LASTEXITCODE) { throw "zip failed: $zip" }
    $size = [math]::Round((Get-Item $zip).Length / 1MB, 1)
    Write-Host "$($zip.Substring($root.Length + 1)): $size MB"
}

# Names of the ZIPs.
$version = ""
if ($Release) {
    $match = Select-String -Path (Join-Path $root "CMakeLists.txt") -Pattern "project\(wplus VERSION ([0-9.]+)" | Select-Object -First 1
    if (-not $match) { throw "no 'project(wplus VERSION ...)' in CMakeLists.txt" }
    $number = (Get-Content (Join-Path $root "build-number.txt") -TotalCount 1).Trim()
    $version = "$($match.Matches[0].Groups[1].Value)-build$number"
    $mainName = "wplus-$version-windows-x64"
    $pluginsName = "wplus-plugins-$version-windows-x64"
} else {
    $mainName = "wplus-windows"
    $pluginsName = "wplus-plugins-windows"
}

Push-Location $root
try {
    if (-not $NoBuild) {
        if (-not (Test-Path (Join-Path $build "CMakeCache.txt"))) { & $cmake --preset windows; if ($LASTEXITCODE) { throw "configure failed" } }
        & $cmake --build --preset windows-release
        if ($LASTEXITCODE) { throw "build failed" }
    }

    $stage = Join-Path ([System.IO.Path]::GetTempPath()) ("wplus-package-" + [guid]::NewGuid())
    New-Item -ItemType Directory -Path $stage | Out-Null
    try {
        # The install step also runs windeployqt (Qt DLLs, qt\ with plugins and translations).
        & $cmake --install $build --config Release --component Runtime --prefix (Join-Path $stage "install") | Out-File (Join-Path $stage "install.log")
        if ($LASTEXITCODE) { throw "install failed (see $stage\install.log)" }

        $app = Join-Path $stage "wplus"
        Copy-Item (Join-Path $stage "install") $app -Recurse # flat on Windows, only the Runtime component
        # Not for users: the C API for other programs, import libraries, debug files.
        Get-ChildItem $app -Recurse -Include *.lib, *.exp, *.pdb, *.ilk, *.log | Remove-Item -Force
        Remove-Item (Join-Path $app "wplus_embed.dll") -ErrorAction SilentlyContinue
        if (-not (Test-Path (Join-Path $app "wplus.exe"))) { throw "wplus.exe missing in the install" }

        # The Visual C++ runtime next to the program (app-local, allowed by Microsoft).
        $crt = $null
        if ($vs) {
            $crt = Get-ChildItem (Join-Path $vs "VC\Redist\MSVC") -Directory -ErrorAction SilentlyContinue |
                   Sort-Object Name -Descending |
                   ForEach-Object { Get-ChildItem (Join-Path $_.FullName "x64") -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue } |
                   Select-Object -First 1
        }
        if ($crt) {
            Copy-Item (Join-Path $crt.FullName "*.dll") $app -Force
        } elseif (-not (Test-Path (Join-Path $app "vcruntime140.dll"))) {
            Write-Warning "Visual C++ runtime not found: the package needs the VC++ redistributable on other computers"
        }

        @"
w+ $version for Windows

Start: wplus.exe (the folder can be anywhere, e.g. C:\Tools\wplus).
Settings and your own data stay in your user profile, not here. A folder "data" next to
wplus.exe makes it portable instead (settings and data then live there).
Optional plugins: unpack wplus-plugins-*.zip into the same place as this ZIP (they go to
wplus\plugins\<plugin>), then switch them on under Preferences > Plugins.
License: Apache 2.0 (LICENSE, NOTICE). Licenses of the parts w+ uses: THIRD-PARTY-NOTICES.md and licenses\.
"@ | Out-File (Join-Path $app "README.txt") -Encoding utf8

        Assert-OnlyRuntimeFiles $app
        New-Item -ItemType Directory -Force -Path $dist | Out-Null
        Remove-Item (Join-Path $dist "wplus") -Recurse -Force -ErrorAction SilentlyContinue
        Copy-Item $app (Join-Path $dist "wplus") -Recurse
        New-Zip $stage "wplus" (Join-Path $dist "$mainName.zip")

        if ($Plugins) {
            # Built with the same generator and Qt as w+.
            $generator = Get-CacheValue "CMAKE_GENERATOR"
            $qt = Get-CacheValue "CMAKE_PREFIX_PATH"
            $pluginStage = Join-Path $stage "plugins"
            $pluginRoot = Join-Path $pluginStage "wplus\plugins"
            $names = @()
            foreach ($project in Get-ChildItem (Join-Path $root "plugins-extra") -Directory | Where-Object { Test-Path (Join-Path $_.FullName "CMakeLists.txt") }) {
                $name = $project.Name
                Write-Host "=== optional plugin: $name"
                $pluginBuild = Join-Path $root "build\release-plugins-windows\$name"
                & $cmake -S $project.FullName -B $pluginBuild -G $generator -A x64 "-DCMAKE_PREFIX_PATH=$qt"
                if ($LASTEXITCODE) { throw "configure of $name failed" }
                & $cmake --build $pluginBuild --config Release
                if ($LASTEXITCODE) { throw "build of $name failed" }
                & $cmake --install $pluginBuild --config Release --component Runtime --prefix $pluginRoot | Out-File (Join-Path $stage "install-$name.log")
                if ($LASTEXITCODE) { throw "install of $name failed (see $stage\install-$name.log)" }
                if (-not (Get-ChildItem (Join-Path $pluginRoot $name) -Filter *.dll -ErrorAction SilentlyContinue)) {
                    throw "plugins-extra\$name installs no DLL into '$name': it needs install rules (COMPONENT Runtime DESTINATION $name)"
                }
                $names += $name
            }
            if ($names.Count -eq 0) {
                Write-Host "no optional plugins in plugins-extra"
            } else {
                if ($Sign) {
                    & (Join-Path $root "tools\release\sign.ps1") -Directory $pluginRoot -PluginsOnly
                    if ($LASTEXITCODE) { throw "signing the optional plugins failed" }
                }
                @"
Optional plugins for w+ $version (Windows): $($names -join ", ")

Unpack this ZIP into the same place as the w+ ZIP: each plugin goes to wplus\plugins\<plugin>.
Or copy a plugin's folder into the "plugins" folder of your w+ data folder
(%APPDATA%\wplus\wplus\plugins, or data\plugins of a portable w+).
w+ lists them under Preferences > Plugins. Each folder has the plugin's README and licenses.
"@ | Out-File (Join-Path $pluginStage "wplus\PLUGINS.txt") -Encoding utf8
                Assert-OnlyRuntimeFiles (Join-Path $pluginStage "wplus")
                New-Zip $pluginStage "wplus" (Join-Path $dist "$pluginsName.zip")
            }
        }

        if ($InstallTo) {
            $target = [System.IO.Path]::GetFullPath($InstallTo)
            if ($target.Length -lt 4) { throw "refusing to replace $target" }
            Remove-Item $target -Recurse -Force -ErrorAction SilentlyContinue
            Copy-Item $app $target -Recurse
            Write-Host "installed to $target"
        }
    } finally {
        Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
} finally {
    Pop-Location
}
