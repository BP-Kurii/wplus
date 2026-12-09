@echo off
rem Release of w+ for Windows:
rem   1. raises the build number in build-number.txt by one (not with --keep-build-number)
rem   2. configures and builds the Release version
rem   3. runs the quick tests (Debug build), unless --skip-tests is given
rem   4. signs w+'s own files (tools\release\sign.ps1; unsigned with a warning without a certificate)
rem   5. packs (tools\package\package_windows.ps1):
rem        dist\wplus-<version>-build<n>-windows-x64.zip           the program, everything the
rem                                                              install rules of "Runtime" install
rem        dist\wplus-plugins-<version>-build<n>-windows-x64.zip   the optional plugins of
rem                                                              plugins-extra\ (not with --no-plugins)
rem      Only what users need plus README and license notes: no tests, test data, headers or logs.
rem The version itself is project(wplus VERSION ...) in CMakeLists.txt.
rem Usage: create_release.bat [--skip-tests] [--no-plugins] [--keep-build-number]
rem   --keep-build-number  use the current number, e.g. when create_release.sh made it for Linux
setlocal EnableExtensions
cd /d "%~dp0"

set "CMAKE_BIN=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
if not exist "%CMAKE_BIN%\cmake.exe" (
    echo cmake not found in "%CMAKE_BIN%".
    exit /b 1
)
set "PATH=%CMAKE_BIN%;C:\Qt\6.8.3\msvc2022_64\bin;%PATH%"

set "SKIP_TESTS="
set "PLUGINS=-Plugins"
set "KEEP_NUMBER="
:options
if "%~1"=="" goto :options_done
if /i "%~1"=="--skip-tests" (
    set "SKIP_TESTS=1"
) else if /i "%~1"=="--no-plugins" (
    set "PLUGINS="
) else if /i "%~1"=="--keep-build-number" (
    set "KEEP_NUMBER=1"
) else (
    echo Unknown option: %~1
    echo Usage: create_release.bat [--skip-tests] [--no-plugins] [--keep-build-number]
    exit /b 2
)
shift
goto :options
:options_done

rem A w+ started from the build folder keeps its files locked.
powershell -NoProfile -Command "if (Get-Process wplus -ErrorAction SilentlyContinue | Where-Object { $_.Path -like '%CD%\build\*' }) { exit 1 }"
if errorlevel 1 (
    echo A w+ from the build folder is running: close it first.
    exit /b 1
)

rem 1. build number
set "BUILD="
set /p BUILD=<build-number.txt
if not defined BUILD set "BUILD=0"
if not defined KEEP_NUMBER (
    set /a BUILD=BUILD+1
)
if not defined KEEP_NUMBER (
    > build-number.txt echo %BUILD%
)
echo === w+ release, build %BUILD% ===

rem 2. configure and build
cmake --preset windows || goto :failed
cmake --build --preset windows-release || goto :failed

rem 3. tests
if defined SKIP_TESTS (
    echo Tests skipped.
) else (
    cmake --build --preset windows || goto :failed
    ctest --preset windows-quick || goto :failed
)

rem 4. signing
powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\sign.ps1 -Directory build\windows\Release || goto :failed

rem 5. packages
powershell -NoProfile -ExecutionPolicy Bypass -File tools\package\package_windows.ps1 -NoBuild -Release -Sign %PLUGINS% || goto :failed

echo.
echo === Done: build %BUILD% ===
dir /b dist\*-build%BUILD%-windows-x64.zip
exit /b 0

:failed
echo.
echo === Release build %BUILD% failed ===
exit /b 1
