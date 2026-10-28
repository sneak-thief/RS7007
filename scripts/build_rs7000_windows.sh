#!/usr/bin/env bash
# Build the native Windows programs from WSL (cross-compiled with MinGW-w64) and copy them to a Windows folder.
#   bash build_rs7000_windows.sh                    zip from /mnt/c/Users/Admin/Downloads, programs to /mnt/c/RS7000
#   bash build_rs7000_windows.sh ZIPDIR OUTDIR      other folders
# Needs: sudo apt install mingw-w64 cmake ninja-build curl  (SDL2 for the panel window is downloaded by this script)
set -euo pipefail

D=${1:-/mnt/c/Users/Admin/Downloads}
OUT=${2:-/mnt/c/RS7000}
ZIP="$D/rs7007.zip"
for old in rs7000-emulation.zip rs7000-boot-sh3jit.zip; do [ -f "$ZIP" ] || [ ! -f "$D/$old" ] || ZIP="$D/$old"; done   # (older packages)

if ! command -v x86_64-w64-mingw32-g++ >/dev/null; then
    echo "error: the MinGW-w64 compiler is missing; install it with: sudo apt install mingw-w64" >&2
    exit 1
fi
if [ ! -f "$ZIP" ]; then
    echo "error: $ZIP not found" >&2
    exit 1
fi

echo A | unzip "$ZIP"                   # answers "A" (replace All) to unzip's overwrite prompt
SRC=rs7007; for old in rs7000-emulation rs7000-lcd; do [ -d "$SRC" ] || SRC=$old; done   # (older packages unpack under their old names)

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
cmake -S "$SRC" -B build-win "${gen[@]}" "${sdl[@]}" -DCMAKE_TOOLCHAIN_FILE="$PWD/$SRC/cmake/mingw-w64-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j"$(nproc)" --target rs7000_boot smcard scsidisk

mkdir -p "$OUT"
cp build-win/rs7000_boot.exe build-win/smcard.exe build-win/scsidisk.exe "$OUT"/
cp "$SRC"/ui/dist/rs7000_panel.html "$SRC"/README_WINDOWS.md "$SRC"/README_NATIVE_PANEL.md "$SRC"/LICENSE "$SRC"/THIRD_PARTY_NOTICES.md "$OUT"/
echo "build OK: $OUT (rs7000_boot.exe, smcard.exe, scsidisk.exe, rs7000_panel.html)"
