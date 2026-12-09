#!/usr/bin/env bash
# Builds the Linux release of w+ and packs it:
#   dist/wplus/              the program folder: bin/ lib/ qt/ share/ (Qt 6 included)
#   dist/<name>.zip          the same folder as a ZIP (top folder "wplus")
#   dist/<plugins name>.zip  with --plugins: the optional plugins of plugins-extra/ (top folder "wplus",
#                            so it unpacks over the program folder into wplus/lib/wplus/plugins/<plugin>)
# What goes in is what the install rules of the component "Runtime" install, so new files are packed
# as soon as they have an install rule; Qt comes from the Qt the build uses (an own Qt or the
# system's Qt 6.8+). Every folder of plugins-extra/ with a CMakeLists.txt is an optional plugin; its
# install rules (component Runtime, destination "<plugin>") give its files.
# Only what the program needs: a check refuses tests, test data, headers, CMake files and logs.
#
#   tools/package/package_linux.sh [--build-dir DIR] [--qt DIR] [--no-build] [--release] [--plugins]
#                                  [--jobs N] [--install-to DIR]
#
# --build-dir  the release build folder (default: build/linux-qt68-release)
# --qt         the Qt installation the build uses (default: CMAKE_PREFIX_PATH of the build, else the system's)
# --no-build   pack what is built already
# --release    name the ZIPs wplus-<version>-build<n>-linux-<arch>.zip / wplus-plugins-...zip
#              (version from CMakeLists.txt, number from build-number.txt) instead of wplus-linux.zip
# --plugins    also build and pack the optional plugins (build/release-plugins-linux/<plugin>)
# --jobs       parallel compile jobs (default 2)
# --install-to also copy the program folder there (e.g. ~/wplus); an existing folder is replaced
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="$root/build/linux-qt68-release"
qt=""
install_to=""
do_build=1
release=0
plugins=0
jobs=2
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) build="$(realpath "$2")"; shift 2 ;;
        --qt) qt="$(realpath "$2")"; shift 2 ;;
        --install-to) install_to="$2"; shift 2 ;;
        --no-build) do_build=0; shift ;;
        --release) release=1; shift ;;
        --plugins) plugins=1; shift ;;
        --jobs) jobs="$2"; shift 2 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done
for tool in cmake readelf ldd zip; do
    command -v "$tool" > /dev/null || { echo "'$tool' is missing (Ubuntu: sudo apt install cmake binutils zip)" >&2; exit 1; }
done
cache="$build/CMakeCache.txt"
[ -f "$cache" ] || { echo "no configured build in $build" >&2; exit 1; }
grep -q '^CMAKE_BUILD_TYPE:STRING=Release' "$cache" || { echo "$build is not a Release build" >&2; exit 1; }
cache_value() { sed -n "s/^$1:[A-Z]*=//p" "$cache" | head -n1; }

# Where this Qt keeps its libraries, plugins and translations.
[ -n "$qt" ] || qt="$(cache_value CMAKE_PREFIX_PATH | cut -d';' -f1)"
qtpaths=""
for candidate in ${qt:+"$qt/bin/qtpaths6" "$qt/bin/qtpaths" "$qt/libexec/qtpaths"} \
                 "$(command -v qtpaths6 || true)" /usr/lib/qt6/bin/qtpaths6 /usr/lib/qt6/bin/qtpaths; do
    if [ -n "$candidate" ] && [ -x "$candidate" ]; then qtpaths="$candidate"; break; fi
done
[ -n "$qtpaths" ] || { echo "qtpaths of Qt 6 not found (use --qt, or install qt6-base-dev-tools)" >&2; exit 1; }
qt_libs="$("$qtpaths" --query QT_INSTALL_LIBS)"
qt_plugins="$("$qtpaths" --query QT_INSTALL_PLUGINS)"
qt_translations="$("$qtpaths" --query QT_INSTALL_TRANSLATIONS)"
[ -e "$qt_libs/libQt6Core.so.6" ] || { echo "no Qt 6 in '$qt_libs' (use --qt)" >&2; exit 1; }
case "$qt_libs" in
    /usr/*|/lib*) system_qt=1 ;; # the system's Qt: only Qt and its own helpers go in, not the whole /usr/lib
    *) system_qt=0 ;;
esac

if [ "$release" = 1 ]; then
    version="$(sed -n 's/^project(wplus VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")"
    [ -n "$version" ] || { echo "no 'project(wplus VERSION ...)' in CMakeLists.txt" >&2; exit 1; }
    version="$version-build$(head -n1 "$root/build-number.txt" | tr -d '[:space:]')"
    main_name="wplus-$version-linux-$(uname -m)"
    plugins_name="wplus-plugins-$version-linux-$(uname -m)"
else
    version=""
    main_name="wplus-linux"
    plugins_name="wplus-plugins-linux"
fi

if [ "$do_build" = 1 ]; then
    # GCC crashes now and then with many jobs on a small machine: a few tries.
    for attempt in 1 2 3 4; do
        if cmake --build "$build" --target wplus wplus_bundled_plugins -j "$jobs"; then break; fi
        [ "$attempt" = 4 ] && exit 1
    done
fi

# Files that never belong in a user package (tests, test data, developer files, debug files).
assert_only_runtime_files() {
    local bad
    bad="$(find "$1" \( -name 'tst_*' -o -name 'fake_claude*' -o -name '*wplus_embed*' -o -name 'editor_demo*' \
                        -o -name '*SamplePlugin*' -o -name '*.a' -o -name '*.h' -o -name '*.hpp' -o -name '*.cmake' \
                        -o -name '*.log' -o \( -name '*.ts' ! -path '*/translations/wplus_*.ts' \) -o -name '*.o' -o -name '*.pc' \
                        -o -type d \( -name include -o -name cmake -o -name tests -o -name assets-test \
                                      -o -name examples -o -name CMakeFiles -o -name pkgconfig \) \) -print)"
    if [ -n "$bad" ]; then
        echo "$bad" | sed "s|^$1/|  not for users: |"
        echo "the package would contain files that are not for users (see above): fix the install rules" >&2
        exit 1
    fi
}

make_zip() { # <folder holding "wplus"> <zip>
    rm -f "$2"
    (cd "$1" && zip -qry "$2" wplus)
    echo "${2#"$root"/}: $(du -h "$2" | cut -f1)"
}

dist="$root/dist"
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
app="$stage/wplus"
cmake --install "$build" --component Runtime --prefix "$app" > "$stage/install.log"
[ -x "$app/bin/wplus" ] || { echo "bin/wplus missing in the install" >&2; exit 1; }

# Qt's plugins in qt/<type>: an own Qt's plugins find lib/ through their RUNPATH ($ORIGIN/../../lib).
mkdir -p "$app/qt/translations"
for type in platforms platformthemes platforminputcontexts xcbglintegrations egldeviceintegrations \
            wayland-decoration-client wayland-graphics-integration-client wayland-shell-integration \
            imageformats iconengines tls printsupport; do
    [ -d "$qt_plugins/$type" ] && cp -a "$qt_plugins/$type" "$app/qt/"
done
for language in de es fr it pl ru ja zh_CN zh_TW da nl; do
    cp -a "$qt_translations/qtbase_$language.qm" "$app/qt/translations/" 2>/dev/null || true
    cp -a "$qt_translations/qt_$language.qm" "$app/qt/translations/" 2>/dev/null || true
done
cat > "$app/bin/qt.conf" <<'EOF'
; Qt's plugins and translations in the qt folder of the program folder.
[Paths]
Plugins = ../qt
Translations = ../qt/translations
EOF

elf_files() { find "$app" -type f \( -name '*.so*' -o -path "$app/bin/wplus" \) ; }
source_of() { # <soname> <resolved path>: where to copy it from, or nothing
    if [ "$system_qt" = 0 ]; then
        # An own Qt: by name from its lib folder (ldd may resolve it to an older system Qt first).
        [ -e "$qt_libs/$1" ] && echo "$qt_libs/$1"
        return 0
    fi
    [ "$2" = - ] && return 0 # not on this system at all
    case "$1" in libQt6*|libicu*|libdouble-conversion*|libb2.so*|libpcre2-16*|libmd4c*) echo "$2" ;; esac
}
# The libraries everything needs from this Qt, by their names (soname), until nothing is missing.
while :; do
    added=0
    while read -r name path; do
        [ -e "$app/lib/$name" ] && continue
        from="$(source_of "$name" "$path")"
        if [ -n "$from" ]; then
            cp -L "$from" "$app/lib/$name"
            added=1
        fi
    done < <(elf_files | while read -r file; do
                 LD_LIBRARY_PATH="$app/lib" ldd "$file" 2>/dev/null | sed -n -e 's/^[[:space:]]*\([^ ]*\) => \(\/[^ ]*\) .*/\1 \2/p' -e 's/^[[:space:]]*\([^ ]*\) => not found.*/\1 -/p'
             done | sort -u)
    [ "$added" = 0 ] && break
done

# The system's Qt has no RUNPATH: give the copied libraries and plugins one, so they find lib/
# (an own Qt's libraries and plugins have one already).
needs_runpath=()
for file in "$app"/lib/* "$app"/qt/*/*.so; do
    [ "$system_qt" = 1 ] && [ -f "$file" ] && [ ! -L "$file" ] || continue
    case "$(basename "$file")" in libwplus_*) continue ;; esac
    readelf -d "$file" 2>/dev/null | grep -qE '\((RUNPATH|RPATH)\)' || needs_runpath+=("$file")
done
if [ "${#needs_runpath[@]}" -gt 0 ]; then
    command -v patchelf > /dev/null || { echo "'patchelf' is missing (sudo apt install patchelf): the system Qt's libraries need a RUNPATH" >&2; exit 1; }
    for file in "${needs_runpath[@]}"; do
        case "$file" in
            "$app"/qt/*) patchelf --set-rpath '$ORIGIN/../../lib' "$file" ;;
            *) patchelf --set-rpath '$ORIGIN' "$file" ;;
        esac
    done
fi

# Everything w+ itself loads must come from the folder. The program on its own; the libraries
# and plugins as the running program loads them, with lib/ loaded already.
problems=0
for file in "$app/bin/wplus" "$app"/lib/*.so* "$app"/lib/wplus/plugins/*.so "$app"/qt/platforms/libqxcb.so; do
    [ -e "$file" ] || continue
    if [ "$file" = "$app/bin/wplus" ]; then
        out="$(env -u LD_LIBRARY_PATH ldd "$file" 2>&1 || true)"
    else
        out="$(LD_LIBRARY_PATH="$app/lib" ldd "$file" 2>&1 || true)"
    fi
    if echo "$out" | grep -q 'not found'; then
        echo "  ${file#"$app"/}: $(echo "$out" | grep 'not found' | tr -s ' \t' ' ' | tr '\n' ';')" >&2
        problems=1
    fi
    if echo "$out" | grep -E 'libQt6[^ ]* => ' | grep -v " => $app/" | grep -q .; then
        echo "  ${file#"$app"/}: uses a Qt library outside the folder" >&2
        problems=1
    fi
done
[ "$problems" = 0 ] || { echo "the program folder is not self-contained (see above)" >&2; exit 1; }

cat > "$app/README.txt" <<EOF
w+ $version for Linux

Start: bin/wplus (the folder can be anywhere; Qt is included).
Settings and your own data stay in your home folder (~/.config, ~/.local/share), not here.
Optional plugins: unpack wplus-plugins-*.zip into the same place as this ZIP (they go to
wplus/lib/wplus/plugins/<plugin>), then switch them on under Preferences > Plugins.
License: Apache 2.0 (share/doc/wplus/LICENSE, NOTICE). Licenses of the parts w+ uses: share/doc/wplus/THIRD-PARTY-NOTICES.md and share/doc/wplus/licenses/.
EOF
assert_only_runtime_files "$app"

mkdir -p "$dist"
rm -rf "$dist/wplus"
cp -a "$app" "$dist/wplus"
make_zip "$stage" "$dist/$main_name.zip"

if [ "$plugins" = 1 ]; then
    # Built with the same generator, compilers and Qt as w+.
    plugin_dir="$(cache_value WPLUS_PLUGIN_INSTALL_DIR)"
    [ -n "$plugin_dir" ] || plugin_dir="lib/wplus/plugins"
    prefix_path="$(cache_value CMAKE_PREFIX_PATH)"
    pstage="$stage/plugins"
    names=()
    for project in "$root"/plugins-extra/*/; do
        [ -f "$project/CMakeLists.txt" ] || continue
        name="$(basename "$project")"
        echo "=== optional plugin: $name"
        pbuild="$root/build/release-plugins-linux/$name"
        cmake -S "$project" -B "$pbuild" -G "$(cache_value CMAKE_GENERATOR)" -DCMAKE_BUILD_TYPE=Release \
              -DCMAKE_C_COMPILER="$(cache_value CMAKE_C_COMPILER)" -DCMAKE_CXX_COMPILER="$(cache_value CMAKE_CXX_COMPILER)" \
              ${prefix_path:+-DCMAKE_PREFIX_PATH="$prefix_path"}
        cmake --build "$pbuild" -j "$jobs"
        cmake --install "$pbuild" --component Runtime --prefix "$pstage/wplus/$plugin_dir" > "$stage/install-$name.log"
        if ! find "$pstage/wplus/$plugin_dir/$name" -name '*.so*' 2>/dev/null | grep -q .; then
            echo "plugins-extra/$name installs no library into '$name': it needs install rules (COMPONENT Runtime DESTINATION $name)" >&2
            exit 1
        fi
        names+=("$name")
    done
    if [ "${#names[@]}" = 0 ]; then
        echo "no optional plugins in plugins-extra"
    else
        cat > "$pstage/wplus/PLUGINS.txt" <<EOF
Optional plugins for w+ $version (Linux): ${names[*]}

Unpack this ZIP into the same place as the w+ ZIP: each plugin goes to wplus/$plugin_dir/<plugin>.
Or copy a plugin's folder into ~/.local/share/wplus/wplus/plugins (your w+ data folder).
w+ lists them under Preferences > Plugins. Each folder has the plugin's README and licenses.
EOF
        assert_only_runtime_files "$pstage/wplus"
        make_zip "$pstage" "$dist/$plugins_name.zip"
    fi
fi

if [ -n "$install_to" ]; then
    target="$(realpath -m "$install_to")"
    case "$target" in "$HOME"|"/"|"") echo "refusing to replace $target" >&2; exit 1 ;; esac
    rm -rf "$target"
    cp -a "$app" "$target"
    echo "installed to $target"
fi
