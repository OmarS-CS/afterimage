#!/usr/bin/env bash
# Invoked by DevTools.ps1 over SSH. Paths below belong to this checkout.
set -euo pipefail
umask 077

action=$1
workspace=$2
mode=$3
qt=$4
jobs=$5
job=$6
[[ $workspace =~ ^[0-9a-f]{32}$ && $job =~ ^[0-9a-f]{32}$ ]]
[[ $mode == Debug || $mode == Release ]]
[[ $jobs == 1 || $jobs == 2 ]]
# A one-vCPU compatibility guest has little headroom for two concurrent
# compiler processes. Match the existing Qt provisioning limit.
if [[ $(getconf _NPROCESSORS_ONLN) == 1 ]]; then jobs=1; fi
[[ $qt == /* || $qt == "~/"* ]] || [[ -z $qt && ( $action == clear || $action == cache ) ]]
if [[ $qt == "~/"* ]]; then qt="$HOME/${qt:2}"; fi

root="$HOME/.cache/darkroom-dev/$workspace"

require_qt_build_tools() {
    if [[ $(uname -sm) != 'Linux x86_64' ]]; then
        printf 'The QtBase build target must be Linux x86_64.\n' >&2
        return 1
    fi
    local tool
    for tool in g++ make pkg-config perl tar xz sha256sum; do
        if ! command -v "$tool" >/dev/null; then
            printf 'QtBase build tool missing: %s. See docs/compatibility.md.\n' "$tool" >&2
            return 1
        fi
    done
    if ! pkg-config --exists xcb xkbcommon-x11 x11-xcb; then
        printf 'QtBase needs the XCB, XKB and X11 development packages. See docs/compatibility.md.\n' >&2
        return 1
    fi
}

require_tools() {
    if [[ $(uname -s) != Linux || $(uname -m) != x86_64 ]]; then
        printf 'The build target must be Linux x86_64.\n' >&2
        return 1
    fi
    local tool path
    for tool in cmake ctest ninja g++ git tar flock sha256sum; do
        if ! command -v "$tool" >/dev/null; then
            printf 'Required tool missing on the Linux target: %s\n' "$tool" >&2
            return 1
        fi
    done
    for path in lib/cmake/Qt5/Qt5Config.cmake plugins/platforms/libqoffscreen.so plugins/imageformats/libqjpeg.so; do
        if [[ ! -f $qt/$path ]]; then
            printf 'Required Qt SDK file missing: %s/%s\n' "$qt" "$path" >&2
            return 1
        fi
    done
    if [[ ! -x $qt/bin/qmake || $("$qt/bin/qmake" -query QT_VERSION) != 5.15.19 ]]; then
        printf 'The Linux Qt SDK must be QtBase 5.15.19 with a runnable qmake: %s\n' "$qt" >&2
        return 1
    fi
}

if [[ $action == verify ]]; then
    require_tools
    printf 'Linux x64 and QtBase 5.15.19 are available.\n'
    exit
fi
if [[ $action == qt-check ]]; then
    require_qt_build_tools
    exit
fi

build="$root/build/Linux-x64-$mode"
if [[ ( $action == clear || $action == cache ) && ! -e $root && ! -L $root ]]; then
    printf 'No Linux build tree found at %s\n' "$build"
    exit
fi

for path in "$HOME/.cache" "$HOME/.cache/darkroom-dev" "$root"; do
    [[ ! -L $path ]]
    mkdir -p -- "$path"
done
real_root=$(realpath -e -- "$root")
[[ $real_root == "$(realpath -e -- "$HOME")/.cache/darkroom-dev/$workspace" ]]
[[ ! -L $root/owner && ! -L $root/lock ]]
if [[ ! -e $root/owner ]]; then
    [[ -z $(ls -A -- "$root") ]]
    (set -o noclobber; printf '%s\n' "$workspace" > "$root/owner")
fi
[[ $(cat -- "$root/owner") == "$workspace" ]]
exec 9>"$root/lock"
flock -x 9
for path in "$root/incoming" "$root/recovery" "$root/build" "$root/jobs"; do
    [[ ! -L $path ]]
    mkdir -p -- "$path"
done
[[ $action != prepare ]] || exit 0

source="$root/source"
temporary="$root/jobs/job-$job"
archive="$root/incoming/$job.tar"
attachment="$root/incoming/$job-sources.zip"
[[ ! -L $build && ! -L $source && ! -L $temporary && ! -L $archive && ! -L $attachment ]]

recovery_name() {
    local label=$1 path="$root/recovery/Linux-x64-$mode-$1-$job"
    [[ ! -e $path && ! -L $path ]]
    printf '%s' "$path"
}

verify_build() {
    if [[ ! -f $build/.darkroom-build || -L $build/.darkroom-build ||
        $(cat -- "$build/.darkroom-build") != "$workspace" ]]; then
        printf 'The workspace does not own the Linux build tree at %s\n' "$build" >&2
        return 1
    fi
}

build_qt() {
    local prefix="$root/qt/$job"
    local build_jobs=$jobs available
    [[ $qt == "$prefix" && ! -L $root/qt && ! -e $prefix && ! -L $prefix ]]
    require_qt_build_tools
    printf '%s  %s\n' '51e91c73abacab81e64efd01bf95794e79c0e605ad80947a024769f0dd620a32' "$archive" | sha256sum -c -
    mkdir -- "$temporary"
    mkdir -p -- "$temporary/src" "$temporary/build" "$root/qt"
    tar -xf "$archive" --strip-components=1 -C "$temporary/src"
    available=$(getconf _NPROCESSORS_ONLN)
    if [[ $available =~ ^[1-9][0-9]*$ ]] && (( available < build_jobs )); then
        build_jobs=$available
    fi
    (
        cd -- "$temporary/build"
        printf 'Configuring shared QtBase for Linux x64.\n'
        "$temporary/src/configure" -prefix "$prefix" -opensource -confirm-license -release -shared \
            -nomake examples -nomake tests -no-opengl -no-openssl -no-dbus -no-icu -no-cups \
            -no-sql-sqlite -qt-libjpeg -xcb -bundled-xcb-xinput
        make -j "$build_jobs"
        make install
    )
    require_tools
    test -f "$prefix/plugins/platforms/libqxcb.so"
}

move_build() {
    if [[ -e $build ]]; then
        verify_build || return
        local backup
        backup=$(recovery_name "$1") || return
        mv -T -- "$build" "$backup" || return
        printf 'Moved Linux build tree from %s\nRecovery copy: %s\n' "$build" "$backup" >&2
        printf '%s' "$backup"
    fi
}

clear_cache() {
    if [[ ! -e $build ]]; then
        printf 'No Linux build tree found at %s\n' "$build"
        return
    fi
    verify_build

    local name path backup index
    local -a entries=() moved=()
    for name in CMakeCache.txt CMakeFiles .darkroom-ready; do
        path="$build/$name"
        if [[ -L $path || ( -e $path && $name == CMakeFiles && ! -d $path ) ||
            ( -e $path && $name != CMakeFiles && ! -f $path ) ]]; then
            printf 'Unexpected CMake state at %s\n' "$path" >&2
            return 1
        fi
        if [[ -e $path ]]; then entries+=("$name"); fi
    done
    if (( ${#entries[@]} == 0 )); then
        printf 'No CMake cache or generated CMake state found at %s\n' "$build"
        return
    fi

    backup=$(recovery_name cache)
    mkdir -- "$backup"
    for name in "${entries[@]}"; do
        if ! mv -T -- "$build/$name" "$backup/$name"; then
            for ((index = ${#moved[@]} - 1; index >= 0; index--)); do
                path="$build/${moved[index]}"
                if [[ -e $path || -L $path ]] || ! mv -T -- "$backup/${moved[index]}" "$path"; then
                    printf 'Could not restore CMake state. Check %s and %s\n' "$build" "$backup" >&2
                    return 1
                fi
            done
            rmdir -- "$backup"
            return 1
        fi
        moved+=("$name")
    done
    printf 'Moved %s from %s\nRecovery copy: %s\n' "${entries[*]}" "$build" "$backup"
}

sync_sources() {
    test -f "$archive"
    mkdir -- "$temporary"
    mkdir -- "$temporary/source"
    tar -xf "$archive" -C "$temporary/source"
    test -f "$temporary/source/CMakeLists.txt"
    [[ ! -L $temporary/source/src && ! -L $temporary/source/tests ]]
    local previous=""
    if [[ -e $source ]]; then
        previous="$root/recovery/source-$job"
        [[ ! -e $previous && ! -L $previous ]]
        mv -T -- "$source" "$previous"
    fi
    if ! mv -T -- "$temporary/source" "$source"; then
        if [[ -n $previous ]]; then mv -T -- "$previous" "$source"; fi
        return 1
    fi
    rm -- "$archive"
}

configure() {
    if [[ ! -e $build ]]; then
        mkdir -- "$build" || return
        (set -o noclobber; printf '%s\n' "$workspace" > "$build/.darkroom-build") || return
    fi
    verify_build || return
    cmake -S "$source" -B "$build" -G Ninja "-DCMAKE_BUILD_TYPE:STRING=$mode" \
        "-DQt5_DIR:PATH=$qt/lib/cmake/Qt5" -DAFTERIMAGE_BUILD_DESKTOP:BOOL=ON -DAFTERIMAGE_BUILD_TESTS:BOOL=ON
}

verify_cache() {
    verify_build
    if [[ ! -f $build/build.ninja || ! -f $build/CMakeCache.txt ]]; then
        printf 'Build files missing. Reconfigure Linux-x64-%s.\n' "$mode" >&2
        return 1
    fi
    if grep -Fxq 'AFTERIMAGE_BUILD_DESKTOP:BOOL=OFF' "$build/CMakeCache.txt"; then
        printf 'Linux-x64-%s requires a desktop build. Reconfigure it.\n' "$mode" >&2
        return 1
    fi
    local setting
    for setting in "CMAKE_BUILD_TYPE:STRING=$mode" "Qt5_DIR:PATH=$qt/lib/cmake/Qt5" \
        "CMAKE_HOME_DIRECTORY:INTERNAL=$source" 'CMAKE_GENERATOR:INTERNAL=Ninja' 'CMAKE_PROJECT_NAME:STATIC=Afterimage'; do
        if ! grep -Fxq "$setting" "$build/CMakeCache.txt"; then
            printf 'CMake settings changed. Reconfigure Linux-x64-%s. Expected %s\n' "$mode" "$setting" >&2
            return 1
        fi
    done
}

run_tests() {
    verify_cache
    test -f "$build/.darkroom-ready"
    grep -Fq AfterimageQt.OffscreenSmoke "$build/CTestTestfile.cmake"
    grep -Fq AfterimageQt.CatalogLifecycle "$build/CTestTestfile.cmake"
    (cd -- "$build" && ctest --output-on-failure)
}

export_binaries() {
    local -a files=(afterimage afterimage-tests afterimage-qt-probe afterimage-qt-shell-test libafterimage-libraw.so)
    mkdir -- "$temporary/binaries"
    for file in "${files[@]}"; do
        test -f "$build/$file"
        cp -p -- "$build/$file" "$temporary/binaries/"
    done
    (cd -- "$temporary/binaries" && sha256sum -- "${files[@]}" > SHA256SUMS)
    tar -cf "$temporary/binaries.tar" -C "$temporary/binaries" -- "${files[@]}" SHA256SUMS
}

package_app() {
    [[ $mode == Release ]]
    command -v zip >/dev/null
    command -v readelf >/dev/null
    command -v ldd >/dev/null
    test -f "$attachment"
    run_tests
    local bundle="$temporary/app"
    mkdir -p -- "$bundle/bin" "$bundle/lib" "$bundle/plugins/platforms" \
        "$bundle/plugins/imageformats" "$bundle/libraw-notices" "$bundle/lcms-notices" \
        "$bundle/metadata-notices" "$bundle/sources"
    cp -p -- "$build/afterimage" "$bundle/bin/"
    cp -p -- "$build/libafterimage-libraw.so" "$bundle/lib/"
    cp -- "$attachment" "$bundle/sources/Corresponding-source.zip"
    for file in LICENSE THIRD_PARTY_NOTICES.md VERSION; do cp -- "$source/$file" "$bundle/$file"; done
    cp -- "$source/docs/package-quick-start.md" "$bundle/QUICK-START.md"
    for file in COPYRIGHT LICENSE.CDDL; do cp -- "$build/libraw-notices/$file" "$bundle/libraw-notices/"; done
    cp -- "$build/lcms-notices/LICENSE" "$bundle/lcms-notices/"
    for file in Adobe-XMP.txt RSA-MD5.txt Expat.txt zlib.txt utf8proc.txt; do
        cp -- "$build/metadata-notices/$file" "$bundle/metadata-notices/"
    done
    cp -R -- "$build/libraw-compat" "$bundle/sources/modified-libraw-files"
    cp -L -- "$qt/plugins/platforms/libqxcb.so" "$bundle/plugins/platforms/"
    cp -L -- "$qt/plugins/platforms/libqoffscreen.so" "$bundle/plugins/platforms/"
    cp -L -- "$qt/plugins/imageformats/libqjpeg.so" "$bundle/plugins/imageformats/"
    local -a scan=("$bundle/bin/afterimage" "$bundle/plugins/platforms/libqxcb.so"
        "$bundle/plugins/platforms/libqoffscreen.so" "$bundle/plugins/imageformats/libqjpeg.so")
    local -a entry_points=("${scan[@]}")
    local dependency entry links needed
    while (("${#scan[@]}" > 0)); do
        needed=$(readelf -d "${scan[0]}")
        scan=("${scan[@]:1}")
        while IFS= read -r dependency; do
            if [[ ! -f $bundle/lib/$dependency ]]; then
                cp -L -- "$qt/lib/$dependency" "$bundle/lib/$dependency"
                scan+=("$bundle/lib/$dependency")
            fi
        done < <(sed -n 's/.*(NEEDED).*\[\(libQt5[^]]*\)\].*/\1/p' <<< "$needed")
    done
    local header
    for entry in "${entry_points[@]}" "$bundle/lib/"*; do
        header=$(LC_ALL=C readelf -h "$entry")
        if [[ $header != *ELF64* || $header != *X86-64* ]]; then
            printf 'Expected an x64 Linux package binary: %s\n' "$entry" >&2
            return 1
        fi
    done
    for entry in "${entry_points[@]}"; do
        links=$(LD_LIBRARY_PATH="$bundle/lib" ldd "$entry")
        if [[ $links == *'not found'* ]]; then
            printf 'Unresolved dependencies for %s:\n%s\n' "$entry" "$links" >&2
            return 1
        fi
    done
    printf '[Paths]\nPrefix=..\nPlugins=plugins\n' > "$bundle/bin/qt.conf"
    cat > "$bundle/afterimage" <<'LAUNCHER'
#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export LD_LIBRARY_PATH="$root/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH
exec "$root/bin/afterimage" "$@"
LAUNCHER
    chmod +x "$bundle/afterimage"
    printf '%s\n' "Afterimage $(cat -- "$source/VERSION") - Linux x64" \
        'Extract on Linux and start ./afterimage. Host X11 and system libraries are required. See QUICK-START.md.' \
        'See sources/Corresponding-source.zip for source and license notices.' > "$bundle/README.txt"
    (cd -- "$bundle" && zip -q -r "$temporary/package.zip" .)
    zip -T "$temporary/package.zip"
    rm -- "$attachment"
}

case "$action" in
    qt-build) build_qt ;;
    configure)
        require_tools
        sync_sources
        backup=$(move_build tree)
        if ! (set -e; configure); then
            move_build failed >/dev/null
            if [[ -n $backup ]]; then mv -T -- "$backup" "$build"; fi
            exit 1
        fi
        ;;
    build|buildtest)
        require_tools
        sync_sources
        if [[ ! -f $build/CMakeCache.txt ]]; then configure; else verify_cache; fi
        if [[ -f $build/afterimage ]]; then
            backup=$(recovery_name binaries)
            mkdir -- "$backup"
            for file in afterimage afterimage-tests afterimage-qt-probe afterimage-qt-shell-test libafterimage-libraw.so; do
                if [[ -f $build/$file ]]; then cp -p -- "$build/$file" "$backup/"; fi
            done
            printf 'Previous binaries: %s\n' "$backup"
        fi
        if [[ -f $build/.darkroom-ready ]]; then
            mv -T -- "$build/.darkroom-ready" "$(recovery_name ready)"
        fi
        printf 'Building with %s compiler job(s).\n' "$jobs"
        cmake --build "$build" --parallel "$jobs"
        for file in afterimage afterimage-tests afterimage-qt-probe afterimage-qt-shell-test; do test -x "$build/$file"; done
        test -f "$build/libafterimage-libraw.so"
        (set -o noclobber; printf 'built\n' > "$build/.darkroom-ready")
        if [[ $action == buildtest ]]; then run_tests; fi
        export_binaries
        ;;
    test) run_tests ;;
    clear)
        if [[ -e $build ]]; then
            move_build tree >/dev/null
        else
            printf 'No Linux build tree found at %s\n' "$build"
        fi
        ;;
    cache) clear_cache ;;
    package)
        require_tools
        mkdir -- "$temporary"
        package_app
        ;;
    cleanup)
        if [[ -d $temporary ]]; then
            [[ $(realpath -e -- "$temporary") == "$real_root/jobs/job-$job" ]]
            rm -rf -- "$temporary"
        fi
        [[ ! -e $archive ]] || rm -- "$archive"
        [[ ! -e $attachment ]] || rm -- "$attachment"
        ;;
    *) printf 'Unknown Linux action.\n' >&2; exit 2 ;;
esac
