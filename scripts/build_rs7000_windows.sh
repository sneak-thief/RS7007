#!/usr/bin/env bash
# Build the native Windows programs from WSL (cross-compiled with MinGW-w64) and copy them to a Windows folder.
#   bash build_rs7000_windows.sh                    the newest rs7007*.zip in /mnt/c/Users/Admin/Downloads, programs to /mnt/c/RS7000
#   bash build_rs7000_windows.sh ZIPDIR OUTDIR      the newest rs7007*.zip in ZIPDIR (e.g. rs7007-fork-2026-10-31.zip)
#   bash build_rs7000_windows.sh FILE.zip OUTDIR    that zip
# Needs: sudo apt install mingw-w64 cmake ninja-build curl  (SDL2 for the panel window is downloaded by this script)
set -euo pipefail

D=${1:-/mnt/c/Users/Admin/Downloads}
OUT=${2:-/mnt/c/RS7000}
if [ -f "$D" ]; then
    ZIP=$D
else
    # the newest package by date (the fork's zips are named rs7007-fork-YYYY-MM-DD[b].zip; older ones rs7007.zip)
    ZIP=$(ls -t "$D"/rs7007*.zip "$D"/rs7000-emulation.zip "$D"/rs7000-boot-sh3jit.zip 2>/dev/null | head -n 1 || true)
fi

if ! command -v x86_64-w64-mingw32-g++ >/dev/null; then
    echo "error: the MinGW-w64 compiler is missing; install it with: sudo apt install mingw-w64" >&2
    exit 1
fi
if [ -z "$ZIP" ] || [ ! -f "$ZIP" ]; then
    echo "error: no rs7007*.zip found in $D (give the zip itself as the first argument)" >&2
    exit 1
fi
echo "building from $ZIP ($(date -r "$ZIP" '+%Y-%m-%d %H:%M'))"

# unpacked into a folder of the script's own (emptied first, so no files are left over from an older package)
UNP=rs7007-winbuild-src
rm -rf "./$UNP"
mkdir "$UNP"
unzip -q "$ZIP" -d "$UNP"
SRC=$UNP/rs7007; for old in rs7000-emulation rs7000-lcd; do [ -d "$SRC" ] || SRC=$UNP/$old; done   # (older packages unpack under their old names)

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

gen=(); command -v ninja >/dev/null && gen=(-G Ninja)
cmake -S "$SRC" -B rs7007-winbuild-out "${gen[@]}" "${sdl[@]}" -DCMAKE_TOOLCHAIN_FILE="$PWD/$SRC/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build rs7007-winbuild-out -j"$(nproc)" --target rs7000_boot smcard scsidisk

mkdir -p "$OUT"
cp rs7007-winbuild-out/rs7000_boot.exe rs7007-winbuild-out/smcard.exe rs7007-winbuild-out/scsidisk.exe "$OUT"/
cp "$SRC"/ui/dist/rs7000_panel.html "$SRC"/README_WINDOWS.md "$SRC"/README_NATIVE_PANEL.md "$SRC"/LICENSE "$SRC"/THIRD_PARTY_NOTICES.md "$OUT"/
echo "build OK: $OUT (rs7000_boot.exe, smcard.exe, scsidisk.exe, rs7000_panel.html), from $(basename "$ZIP")"
