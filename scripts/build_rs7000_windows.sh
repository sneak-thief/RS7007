#!/usr/bin/env bash
# Build RS7007 from a package zip, in WSL: the native Windows programs (cross-compiled with MinGW-w64, copied to a
# Windows folder) and the Linux programs for WSL itself (copied to a folder in your WSL home).
#
#   bash build_rs7000_windows.sh                              the newest rs7007*.zip in /mnt/c/Users/Admin/Downloads
#                                                             (by the date in its name; see pick_zip);
#                                                             Windows programs to /mnt/c/RS7000, WSL programs to ~/rs7007
#   bash build_rs7000_windows.sh ZIPDIR WINOUT [WSLOUT]       the newest rs7007*.zip in ZIPDIR
#   bash build_rs7000_windows.sh FILE.zip WINOUT [WSLOUT]     that zip
#   --windows-only / --wsl-only (anywhere on the line)        build only one of the two
#   --which                                                   only say which zip it would build, and stop
#   --vst3                                                    also build the VST3 plug-in (README_VST3.md): WINOUT/RS7007.vst3
#   --vst3-only                                               build only the VST3 plug-in
#
# Needs: sudo apt install mingw-w64 cmake ninja-build curl unzip       (Windows; SDL2 for its panel window is downloaded;
#                                                                       --vst3 also needs git, for JUCE)
#        sudo apt install g++ cmake ninja-build libsdl2-dev libpulse0  (WSL; without libsdl2-dev no --panel-native window,
#                                                                       libpulse0 is for --audio pulse / --audio-in pulse)
# The WSL programs go to the Linux file system on purpose: programs run from /mnt/c are slow to start and lose their
# execute permission on some setups.
set -euo pipefail

WIN=1 WSL=1 WHICH=0 VST3=0
args=()
for a in "$@"; do
    case $a in
        --windows-only) WSL=0 ;;
        --wsl-only) WIN=0 ;;
        --which) WHICH=1 ;;
        --vst3) VST3=1 ;;
        --vst3-only) VST3=1 WIN=0 WSL=0 ;;
        -h|--help) sed -n '2,20p' "$0"; exit 0 ;;
        *) args+=("$a") ;;
    esac
done
if [ $WIN = 0 ] && [ $WSL = 0 ] && [ $VST3 = 0 ]; then echo "error: --windows-only and --wsl-only together build nothing" >&2; exit 1; fi

D=${args[0]:-/mnt/c/Users/Admin/Downloads}
OUT=${args[1]:-/mnt/c/RS7000}
WSL_OUT=${args[2]:-$HOME/rs7007}
# Which package to build when given a folder. A date in the name wins (rs7007-main-2026-11-03.zip, then the b / c
# re-issues of the same day); a zip without one (rs7007.zip, RS7007-main.zip from GitHub) is used only when there is
# no dated one, newest file first. The modification time alone is not trusted: Windows and browsers can give an old
# download a new one. Zips without a CMakeLists.txt (sample sets and the like) are skipped.
pick_zip() {
    local f b key best="" bestkey=""
    shopt -s nullglob nocaseglob
    for f in "$1"/rs7007*.zip "$1"/rs7000-emulation.zip "$1"/rs7000-boot-sh3jit.zip; do
        [ -f "$f" ] || continue
        b=$(basename "$f")
        # (the listing is read whole: with pipefail, grep -q stopping early would fail the pipe on a large zip)
        local names
        names=$(unzip -Z1 "$f" 2>/dev/null) || { echo "  skipped: $b (not a readable zip)" >&2; continue; }
        if ! grep -qE '(^|/)CMakeLists\.txt$' <<<"$names"; then echo "  skipped: $b (no source tree in it)" >&2; continue; fi
        if [[ $b =~ ([0-9]{4}-[0-9]{2}-[0-9]{2})([a-z]?)\.zip$ ]]; then
            key="2 ${BASH_REMATCH[1]} ${BASH_REMATCH[2]:-0}"
        else
            key="1 $(date -r "$f" '+%Y-%m-%d %H%M%S')"
        fi
        echo "  candidate: $b ($key)" >&2
        if [ -z "$bestkey" ] || [[ "$key" > "$bestkey" ]]; then best=$f; bestkey=$key; fi
    done
    shopt -u nullglob nocaseglob
    printf '%s' "$best"
}
if [ -f "$D" ]; then
    ZIP=$D
else
    ZIP=$(pick_zip "$D")
fi

if [ $WHICH = 1 ]; then
    if [ -n "$ZIP" ]; then echo "would build from $ZIP"; else echo "no package found in $D"; fi
    exit 0
fi

# ---- check the tools first, so a missing package is reported before anything is built
missing=()
command -v cmake >/dev/null || missing+=(cmake)
command -v unzip >/dev/null || missing+=(unzip)
if [ $WIN = 1 ] || [ $VST3 = 1 ]; then
    command -v x86_64-w64-mingw32-g++ >/dev/null || missing+=(mingw-w64)
    command -v curl >/dev/null || missing+=(curl)
fi
if [ $WSL = 1 ]; then
    command -v g++ >/dev/null || missing+=(g++)
fi
if [ $VST3 = 1 ]; then
    command -v git >/dev/null || missing+=(git)                 # (JUCE is fetched with git)
fi
if [ ${#missing[@]} -gt 0 ]; then
    echo "error: missing: ${missing[*]}; install with: sudo apt install ${missing[*]}" >&2
    exit 1
fi
if [ -z "$ZIP" ] || [ ! -f "$ZIP" ]; then
    echo "error: no rs7007*.zip found in $D (give the zip itself as the first argument)" >&2
    exit 1
fi
echo "building from $ZIP ($(date -r "$ZIP" '+%Y-%m-%d %H:%M')); to build another, give the zip itself as the first argument"

# unpacked into a folder of the script's own (emptied first, so no files are left over from an older package)
UNP=rs7007-winbuild-src
rm -rf "./$UNP"
mkdir "$UNP"
unzip -q "$ZIP" -d "$UNP"
# Whatever the zip's top folder is called (rs7007, RS7007-main from GitHub, older packages' names), it becomes
# $UNP/rs7007, so the build folders below always see the same source path and can be reused between packages.
top=$(find "$UNP" -mindepth 1 -maxdepth 1 -type d | head -n 1)
if [ -z "$top" ] || [ ! -f "$top/CMakeLists.txt" ]; then echo "error: $ZIP does not hold an RS7007 source tree" >&2; exit 1; fi
[ "$top" = "$UNP/rs7007" ] || mv "$top" "$UNP/rs7007"
SRC=$UNP/rs7007

gen=(); command -v ninja >/dev/null && gen=(-G Ninja)
docs=("$SRC"/README_NATIVE_PANEL.md "$SRC"/LICENSE "$SRC"/THIRD_PARTY_NOTICES.md)
done_msg=()

# ---- Windows (MinGW-w64 cross build) -------------------------------------------------------------------------
if [ $WIN = 1 ]; then
    echo "=== Windows programs"
    # SDL2 for the native panel window (--panel-native), linked into the .exe: downloaded once from libsdl.org's GitHub
    SDL_VER=2.30.9
    SDL_DIR="$PWD/SDL2-$SDL_VER"
    if [ ! -d "$SDL_DIR/x86_64-w64-mingw32" ]; then
        echo "downloading SDL2 $SDL_VER (MinGW development package)"
        curl -fsSL -o "SDL2-$SDL_VER-mingw.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL2-devel-$SDL_VER-mingw.tar.gz" \
            && tar xzf "SDL2-$SDL_VER-mingw.tar.gz" \
            || echo "warning: could not download SDL2; building without the native panel window (the browser panel still works)" >&2
    fi
    sdl=(); [ -d "$SDL_DIR/x86_64-w64-mingw32" ] && sdl=(-DSDL2_DIR="$SDL_DIR/x86_64-w64-mingw32/lib/cmake/SDL2")

    cmake -S "$SRC" -B rs7007-winbuild-out "${gen[@]}" "${sdl[@]}" -DCMAKE_TOOLCHAIN_FILE="$PWD/$SRC/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release
    cmake --build rs7007-winbuild-out -j"$(nproc)" --target rs7000_boot smcard scsidisk

    mkdir -p "$OUT"
    cp rs7007-winbuild-out/rs7000_boot.exe rs7007-winbuild-out/smcard.exe rs7007-winbuild-out/scsidisk.exe "$OUT"/
    cp "$SRC"/ui/dist/rs7000_panel.html "$SRC"/README_WINDOWS.md "${docs[@]}" "$OUT"/
    done_msg+=("Windows: $OUT (rs7000_boot.exe, smcard.exe, scsidisk.exe, rs7000_panel.html)")
fi

# ---- the VST3 plug-in (MinGW-w64, JUCE 7 downloaded at configure time) -------------------------------------------
if [ $VST3 = 1 ]; then
    echo "=== VST3 plug-in"
    jobs=$(nproc); [ "$jobs" -gt 4 ] && jobs=4                 # JUCE's big units need about 1.5 GB each to compile
    cmake -S "$SRC" -B rs7007-vst3build-out "${gen[@]}" -DRS7007_PLUGIN=ON -DCMAKE_TOOLCHAIN_FILE="$PWD/$SRC/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release
    cmake --build rs7007-vst3build-out -j"$jobs" --target RS7007_VST3
    mkdir -p "$OUT"
    rm -rf "${OUT:?}/RS7007.vst3"
    cp -r rs7007-vst3build-out/plugin/RS7007_artefacts/Release/VST3/RS7007.vst3 "$OUT"/
    cp "$SRC"/README_VST3.md "${docs[@]}" "$OUT"/
    done_msg+=("VST3: $OUT/RS7007.vst3 (copy the folder to C:\\Program Files\\Common Files\\VST3, see README_VST3.md)")
fi

# ---- WSL (native Linux build) ----------------------------------------------------------------------------------
if [ $WSL = 1 ]; then
    echo "=== WSL (Linux) programs"
    # SDL2 comes from the distribution here (libsdl2-dev); CMake leaves the panel window out when it is not installed
    if ! { command -v pkg-config >/dev/null && pkg-config --exists sdl2; } && [ ! -f /usr/include/SDL2/SDL.h ]; then
        echo "note: libsdl2-dev is not installed, so the WSL build has no --panel-native window (the browser panel works);" \
             "sudo apt install libsdl2-dev adds it" >&2
    fi
    cmake -S "$SRC" -B rs7007-wslbuild-out "${gen[@]}" -DCMAKE_BUILD_TYPE=Release
    cmake --build rs7007-wslbuild-out -j"$(nproc)" --target rs7000_boot smcard scsidisk

    mkdir -p "$WSL_OUT"
    cp rs7007-wslbuild-out/rs7000_boot rs7007-wslbuild-out/smcard rs7007-wslbuild-out/scsidisk "$WSL_OUT"/
    cp "$SRC"/ui/dist/rs7000_panel.html "$SRC"/README.md "${docs[@]}" "$WSL_OUT"/
    done_msg+=("WSL: $WSL_OUT (rs7000_boot, smcard, scsidisk, rs7000_panel.html)")
    ldconfig -p 2>/dev/null | grep -q libpulse-simple.so.0 \
        || echo "note: libpulse0 is not installed: --audio pulse needs it in WSL (sudo apt install libpulse0)" >&2
fi

echo "build OK from $(basename "$ZIP"):"
for m in "${done_msg[@]}"; do echo "  $m"; done
