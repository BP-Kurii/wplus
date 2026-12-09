#!/usr/bin/env bash
# Release of w+ for Linux, built on Ubuntu:
#   1. raises the build number in build-number.txt by one (not with --keep-build-number)
#   2. configures and builds the Release version in build/linux-release (GCC, Ninja)
#   3. runs the quick tests of that build, unless --skip-tests is given
#   4. packs (tools/package/package_linux.sh):
#        dist/wplus-<version>-build<n>-linux-<arch>.zip           the program with Qt, everything
#                                                               the install rules of "Runtime" install
#        dist/wplus-plugins-<version>-build<n>-linux-<arch>.zip   the optional plugins of plugins-extra/
#                                                               (not with --no-plugins)
#      Only what users need plus README and license notes: no tests, test data, headers or logs.
# The version itself is project(wplus VERSION ...) in CMakeLists.txt.
#
#   ./create_release.sh [--skip-tests] [--no-plugins] [--keep-build-number] [--qt DIR] [--jobs N]
#
# --keep-build-number  use the current number, e.g. when create_release.bat made it for Windows
# --qt DIR             a Qt 6.8 or newer of its own (e.g. ~/Qt/6.8.3/gcc_64 from the Qt installer or
#                      aqtinstall); without it the system's Qt (sudo apt install qt6-base-dev
#                      qt6-base-dev-tools qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools; Ubuntu 25.04 or newer)
# --jobs N             parallel compile jobs (default: the number of processors, at most 4,
#                      because GCC needs much memory for some files)
#
# Needs: sudo apt install build-essential cmake ninja-build zip binutils (and patchelf with the system's Qt)
set -euo pipefail
cd "$(dirname "$0")"
root="$(pwd)"

skip_tests=0
plugins="--plugins"
keep_number=0
qt=""
jobs="$(nproc 2>/dev/null || echo 2)"
[ "$jobs" -gt 4 ] && jobs=4
usage() { sed -n 's/^#   \(\.\/create_release.sh.*\)/\1/p' "$0" >&2; }
while [ $# -gt 0 ]; do
    case "$1" in
        --skip-tests) skip_tests=1; shift ;;
        --no-plugins) plugins=""; shift ;;
        --keep-build-number) keep_number=1; shift ;;
        --qt) qt="$(realpath "$2")"; shift 2 ;;
        --jobs) jobs="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage; exit 2 ;;
    esac
done
for tool in cmake ninja g++ zip readelf; do
    command -v "$tool" > /dev/null || {
        echo "'$tool' is missing: sudo apt install build-essential cmake ninja-build zip binutils" >&2
        exit 1
    }
done

# 1. build number
build_number="$(head -n1 build-number.txt 2>/dev/null | tr -d '[:space:]')"
[ -n "$build_number" ] || build_number=0
if [ "$keep_number" = 0 ]; then
    build_number=$((build_number + 1))
    echo "$build_number" > build-number.txt
fi
echo "=== w+ release, build $build_number ==="
failed() { echo; echo "=== Release build $build_number failed ===" >&2; }
trap failed ERR

# 2. configure and build
build="$root/build/linux-release"
if ! cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release ${qt:+-DCMAKE_PREFIX_PATH="$qt"}; then
    echo "Configuring failed. w+ needs Qt 6.8 or newer: the system's Qt (Ubuntu 25.04 or newer) or --qt DIR." >&2
    exit 1
fi
if [ "$skip_tests" = 1 ]; then
    cmake --build "$build" --target wplus wplus_bundled_plugins -j "$jobs"
else
    cmake --build "$build" -j "$jobs"
fi

# 3. tests (the quick ones, as ctest --preset linux-quick)
if [ "$skip_tests" = 1 ]; then
    echo "Tests skipped."
else
    ctest --test-dir "$build" --label-exclude slow --output-on-failure -j "$jobs"
fi

# 4. packages
tools/package/package_linux.sh --build-dir "$build" ${qt:+--qt "$qt"} --no-build --release $plugins --jobs "$jobs"

echo
echo "=== Done: build $build_number ==="
ls -1 dist/*-build"$build_number"-linux-*.zip
