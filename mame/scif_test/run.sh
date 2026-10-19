#!/bin/sh
# Build and run the MAME-device tests (SCIF and SCI). Usage: MAME_SRC=/path/to/mame/src ./run.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
MAME_SRC=${MAME_SRC:-/home/claude/mame-src/mame/src}
B=${B:-$HERE/build}
rm -rf "$B"; mkdir -p "$B"
cp "$HERE"/shim/emu.h "$HERE"/shim/logmacro.h "$B"/
cp "$MAME_SRC"/emu/diserial.h "$MAME_SRC"/emu/diserial.cpp "$B"/
cp "$MAME_SRC"/devices/cpu/sh/sh7709s_scif.h "$MAME_SRC"/devices/cpu/sh/sh7709s_scif.cpp "$B"/
cp "$MAME_SRC"/devices/cpu/sh/sh7709s_sci.h "$MAME_SRC"/devices/cpu/sh/sh7709s_sci.cpp "$B"/
cp "$HERE"/scif_mame_test.cpp "$HERE"/sci_mame_test.cpp "$B"/
cd "$B"
FLAGS="-std=c++20 -O1 -g -Wall -fsanitize=address,undefined -I."
g++ $FLAGS -c diserial.cpp -o diserial.o
g++ $FLAGS diserial.o sh7709s_scif.cpp scif_mame_test.cpp -o scif_mame_test
g++ $FLAGS diserial.o sh7709s_sci.cpp sci_mame_test.cpp -o sci_mame_test
echo "== SCIF"; ./scif_mame_test
echo "== SCI";  ./sci_mame_test
