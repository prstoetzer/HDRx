#!/bin/bash
# Build HDRx.app on this Mac.
#
#   tools/macos/build_app.sh [options]
#
#   --install     copy the app to /Applications (or ~/Applications)
#   --dmg         also make a disk image
#   --no-brew     do not run "brew install" (the libraries are already there)
#   --clean       start from an empty build directory
#   --jobs N      parallel compile jobs (default: all cores)
#
# Needs the Xcode command line tools and Homebrew. Installs (once) with brew:
# cmake pkgconf fftw airspy airspyhf sdl2. Builds, runs the tests, bundles the
# libraries into the app so it runs without Homebrew, checks the result, and
# writes dist/HDRx.app and dist/HDRx-<version>-macos-<arch>.zip.

set -e
set -o pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
build="$root/build-macos"
dist="$root/dist"
do_install=0
do_dmg=0
use_brew=1
clean=0
jobs=""

usage() { sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --install) do_install=1 ;;
        --dmg) do_dmg=1 ;;
        --no-brew) use_brew=0 ;;
        --clean) clean=1 ;;
        --jobs|-j) shift; jobs="$1" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build_app.sh: unknown option $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

bold=$(printf '\033[1m'); red=$(printf '\033[31m'); green=$(printf '\033[32m'); off=$(printf '\033[0m')
step() { printf '\n%s==> %s%s\n' "$bold" "$*" "$off"; }
die() { printf '%sbuild_app.sh: %s%s\n' "$red" "$*" "$off" >&2; exit 1; }

[ "$(uname -s)" = Darwin ] || die "this builds the macOS app; on Linux use cmake directly (see the README)"
arch="$(uname -m)"
if [ "$arch" = x86_64 ] && [ "$(sysctl -n sysctl.proc_translated 2>/dev/null)" = 1 ]; then
    die "this shell runs under Rosetta. Use a native Terminal, or: arch -arm64 /bin/bash $0"
fi
version="$(sed -n 's/^project(hdrx VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")"
[ -n "$version" ] || die "cannot read the version from CMakeLists.txt"
[ -n "$jobs" ] || jobs="$(sysctl -n hw.ncpu)"

# ------------------------------------------------------------------ tools
step "Checking the tools"
xcode-select -p >/dev/null 2>&1 || die "the Xcode command line tools are missing: run  xcode-select --install  then run this again"
command -v python3 >/dev/null 2>&1 || die "python3 is missing (it comes with the Xcode command line tools)"

brew_bin=""
if command -v brew >/dev/null 2>&1; then brew_bin="$(command -v brew)"
elif [ -x /opt/homebrew/bin/brew ]; then brew_bin=/opt/homebrew/bin/brew
elif [ -x /usr/local/bin/brew ]; then brew_bin=/usr/local/bin/brew
fi
if [ -n "$brew_bin" ]; then
    eval "$("$brew_bin" shellenv)"
    prefix="$(brew --prefix)"
    echo "Homebrew: $prefix"
elif [ "$use_brew" = 1 ]; then
    die "Homebrew is needed for the libraries. Install it from https://brew.sh, then run this again."
else
    prefix=""
fi

if [ "$use_brew" = 1 ]; then
    missing=""
    for f in cmake pkgconf fftw airspy airspyhf sdl2; do
        brew list --versions "$f" >/dev/null 2>&1 || missing="$missing $f"
    done
    if [ -n "$missing" ]; then
        step "Installing with Homebrew:$missing"
        # shellcheck disable=SC2086
        brew install $missing
    else
        echo "Libraries: all installed (cmake pkgconf fftw airspy airspyhf sdl2)"
    fi
fi
command -v cmake >/dev/null 2>&1 || die "cmake not found"
command -v pkg-config >/dev/null 2>&1 || die "pkg-config not found (brew install pkgconf)"
for pc in fftw3f libairspy libairspyhf sdl2; do
    pkg-config --exists "$pc" || die "pkg-config cannot find $pc"
done
echo "fftw $(pkg-config --modversion fftw3f), libairspy $(pkg-config --modversion libairspy), libairspyhf $(pkg-config --modversion libairspyhf), SDL $(pkg-config --modversion sdl2)"

# ------------------------------------------------------------------ build
[ "$clean" = 1 ] && rm -rf "$build"
mkdir -p "$build"
macos_major="$(sw_vers -productVersion | cut -d. -f1)"
step "Configuring ($arch, macOS $macos_major.0 and later)"
log="$build/configure.log"
set +e
cmake -S "$root" -B "$build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DHDRX_BUILD_APP=ON \
    -DHDRX_NATIVE=OFF \
    -DCMAKE_OSX_ARCHITECTURES="$arch" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$macos_major.0" \
    ${prefix:+-DCMAKE_PREFIX_PATH="$prefix"} > "$log" 2>&1
status=$?
set -e
grep -E "^-- HDRx" "$log" | sed 's/^-- /  /' || true
if [ "$status" != 0 ]; then
    tail -n 30 "$log" >&2
    die "cmake failed (the whole log is in $log)"
fi

step "Building with $jobs jobs (a minute or two)"
log="$build/build.log"
set +e
cmake --build "$build" --config Release -j "$jobs" 2>&1 | tee "$log" | grep --line-buffered -E "error:|warning:|Built target (hdrx|hdrx_app|hdrx_tests)$"
status=${PIPESTATUS[0]}
set -e
[ "$status" = 0 ] || die "the build failed (the errors are above; the whole log is in $log)"
[ -x "$build/hdrx" ] && [ -d "$build/HDRx.app" ] || die "the build did not produce hdrx and HDRx.app (see $log)"

step "Running the tests"
"$build/hdrx_tests" | tail -n 3
"$build/hdrx_tests" >/dev/null || die "unit tests failed: run build-macos/hdrx_tests"

# ------------------------------------------------------------------ app bundle
step "Assembling dist/HDRx.app"
app="$dist/HDRx.app"
mkdir -p "$dist"
rm -rf "$app"
ditto "$build/HDRx.app" "$app"
# the command line receiver lives next to the app's executable and uses the same libraries
cp "$build/hdrx" "$app/Contents/MacOS/hdrx-cli"
mkdir -p "$app/Contents/Resources"
cp "$root/LICENSE" "$root/THIRD_PARTY.md" "$app/Contents/Resources/"

sdl3=""
for c in "$prefix/opt/sdl3/lib/libSDL3.dylib" "$(pkg-config --variable=libdir sdl3 2>/dev/null)/libSDL3.dylib"; do
    if [ -f "$c" ]; then sdl3="$c"; break; fi
done
sdl2_lib="$(pkg-config --variable=libdir sdl2)/libSDL2-2.0.0.dylib"
also=""
if [ -f "$sdl2_lib" ] && grep -q "libSDL3" "$sdl2_lib" 2>/dev/null; then
    # sdl2-compat loads SDL3 with dlopen(), so nothing in a load command names it
    [ -n "$sdl3" ] || die "SDL2 here is sdl2-compat, but libSDL3.dylib was not found (brew install sdl3)"
    also="--also $sdl3"
fi
# shellcheck disable=SC2086
python3 "$here/bundle_dylibs.py" "$app" $also

# ------------------------------------------------------------------ checks
step "Checking the app"
leak() {
    # the dyld log of a run: "dyld[pid]: /path", or on macOS 15 "dyld[pid]: <uuid> /path"
    # (its other lines, such as "move loaded to delayed: ...", are not loads). Any library
    # from outside the bundle and the system is a problem.
    grep -E "^dyld\[[0-9]+\]: " | sed -E 's/^dyld\[[0-9]+\]: (<[0-9A-Fa-f-]+> )?//' | grep "^/" |
        grep -vE "^(/usr/lib/|/System/|/Library/Apple/|$app/)" || true
}
if ! out="$(DYLD_PRINT_LIBRARIES=1 "$app/Contents/MacOS/hdrx-cli" --version 2>&1)"; then
    echo "$out" >&2
    die "hdrx-cli does not start"
fi
echo "$out" | grep -v "^dyld" | sed 's/^/  /'
bad="$(echo "$out" | leak)"
if [ -n "$bad" ]; then
    echo "$bad" >&2
    die "hdrx-cli loads the libraries above from outside the app"
fi

# opens a window for a moment: SDL, the renderer, fonts and the audio driver
if out="$(DYLD_PRINT_LIBRARIES=1 "$app/Contents/MacOS/HDRx" --check --config-dir "$build/check-config" 2>&1)"; then
    echo "$out" | grep -v "^dyld" | grep -E "check:|receiver:" | sed 's/^/  /' || true
    bad="$(echo "$out" | leak)"
    if [ -n "$bad" ]; then
        echo "$bad" >&2
        die "HDRx loads the libraries above from outside the app"
    fi
    if [ -n "$also" ] && echo "$out" | grep -q "^dyld" && ! echo "$out" | grep -q "Frameworks/libSDL3.dylib"; then
        die "HDRx did not load the bundled SDL3"
    fi
else
    echo "$out" | grep -v "^dyld" | tail -n 5 >&2
    if echo "$out" | grep -q "Library not loaded"; then die "HDRx cannot find a library"; fi
    # GitHub's macOS runners have a screen, so in a GitHub Actions build the check has to pass
    if [ "${GITHUB_ACTIONS:-}" = true ]; then die "HDRx --check failed"; fi
    echo "  (HDRx --check failed with the messages above. Over ssh, with no screen, that is expected;"
    echo "   at the Mac itself it is a problem: please send those lines.)"
fi

# decode the recordings in samples/ (decompressed once, next to the .xz files)
for x in "$root"/samples/*.xz; do
    [ -f "$x" ] || continue
    raw="${x%.xz}"
    if [ ! -f "$raw" ]; then
        echo "Unpacking $(basename "$x")"
        python3 -c 'import lzma,shutil,sys; shutil.copyfileobj(lzma.open(sys.argv[1]), open(sys.argv[2], "wb"), 1 << 20)' "$x" "$raw"
    fi
done
selftest() {   # file, seconds, expected name
    local f="$1" secs="$2" want="$3" json="$build/selftest.json"
    [ -f "$f" ] || return 0
    "$app/Contents/MacOS/hdrx-cli" -r "$f" --fast --no-loop -t "$secs" -q --json "$json" >/dev/null 2>&1 || die "hdrx-cli could not decode $(basename "$f")"
    python3 - "$json" "$want" "$(basename "$f")" <<'PY' || die "decode check failed"
import json, sys
j = json.load(open(sys.argv[1]))
ok = sum(p["frames_ok"] for p in j["programs"])
name = j.get("name") or "-"
print("  %-28s %s, %s, %d audio frames, audio source %s" % (sys.argv[3], name, j.get("service_mode") or "-", ok, j["mixer"]["source"]))
sys.exit(0 if (name == sys.argv[2] and ok > 0) else 1)
PY
}
selftest "$root/samples/sample_1488375.cu8" 12 KUT
selftest "$root/samples/am_hd_test_46512.cs16" 30 WXYZ

# ------------------------------------------------------------------ packages
step "Packaging"
zip="$dist/HDRx-$version-macos-$arch.zip"
rm -f "$zip"
(cd "$dist" && ditto -c -k --keepParent HDRx.app "$zip")
echo "$zip"
if [ "$do_dmg" = 1 ]; then
    dmg="$dist/HDRx-$version-macos-$arch.dmg"
    stage="$build/dmg"
    rm -rf "$stage" "$dmg"
    mkdir -p "$stage"
    ditto "$app" "$stage/HDRx.app"
    ln -s /Applications "$stage/Applications"
    hdiutil create -quiet -volname "HDRx $version" -srcfolder "$stage" -ov -format UDZO "$dmg"
    echo "$dmg"
fi
dest=""
if [ "$do_install" = 1 ]; then
    dest=/Applications
    [ -w "$dest" ] || { dest="$HOME/Applications"; mkdir -p "$dest"; }
    rm -rf "$dest/HDRx.app"
    ditto "$app" "$dest/HDRx.app"
    echo "Installed $dest/HDRx.app"
fi

where="${dest:-$dist}"
min_macos="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$app/Contents/Info.plist" 2>/dev/null || echo "$macos_major.0")"
printf '\n%sDone.%s HDRx %s for %s, macOS %s and later.\n\n' "$green" "$off" "$version" "$arch" "$min_macos"
echo "  Open the app:          open \"$where/HDRx.app\""
echo "  Try it without a radio: drag samples/sample_1488375.cu8 onto the HDRx window"
echo "  Command line receiver: \"$where/HDRx.app/Contents/MacOS/hdrx-cli\" --help"
echo "  (to type just hdrx:    ln -s \"$where/HDRx.app/Contents/MacOS/hdrx-cli\" \"${prefix:-/usr/local}/bin/hdrx\")"
