#!/bin/sh
# Regression check for the SmartMedia card in the real-dump cold boot (needs the owner's dumps).
#   scripts/card_check.sh BUILD/rs7000_boot real.bin ic93_style.bin
# 1. SAVE (0x24): with a card the page shows the free space ("KB FREE" with digits), without one asterisks.
# 2. LOAD (0x25) then OK (F4, 0x3B) on a card holding PAT1.R2P, PAT2.R2P and ALL1.R2A lists the files (the default
#    file type is PATT, so ALL-DATA and pattern files are listed).
# The pictures are compared with python3 + PIL (skipped without).
set -u
exe=${1:?rs7000_boot}; flash=${2:?4 MB flash image}; style=${3:?IC93 image}
dir=$(mktemp -d); mkdir "$dir/card"; fail=0
for f in PAT1.R2P PAT2.R2P ALL1.R2A SONG1.R2S; do head -c 3000 /dev/zero | tr '\0' 'x' > "$dir/card/$f"; done
run() { "$exe" "$flash" --cold --style-rom "$style" --max 400000000 "$@" > "$dir/log" 2>&1; }
run --card "$dir/card" --key 24@300M+20M --png "$dir/save_card.png"
grep -q "SmartMedia: .*page_reads=[2-9][0-9][0-9][0-9]" "$dir/log" && echo "  ok   the OS scanned the card" || { echo "  FAIL no card scan"; fail=1; }
run --key 24@300M+20M --png "$dir/save_none.png"
run --card "$dir/card" --key 25@300M+10M --key 3B@335M+3M --png "$dir/load_card.png"
if python3 -c "import PIL" 2>/dev/null; then
    python3 - "$dir" <<'PY' || fail=1
import sys
from PIL import Image
d = sys.argv[1]
def dark(name, box):
    im = Image.open(f"{d}/{name}.png").convert("L").crop(box)
    return sum(1 for p in im.tobytes() if p < 100)
a = dark("save_card", (560, 40, 730, 62)); b = dark("save_none", (560, 40, 730, 62))
ok = True
print("  %s  SAVE page: free-space digits (%d dark pixels) differ from the asterisks (%d)" % ("ok  " if a != b else "FAIL", a, b)); ok &= a != b
n = dark("load_card", (60, 70, 460, 200))
print("  %s  LOAD list shows files (%d dark pixels in the list area)" % ("ok  " if n > 400 else "FAIL", n)); ok &= n > 400
sys.exit(0 if ok else 1)
PY
else
    echo "  skip picture checks (no python3/PIL)"
fi
rm -rf "$dir"
[ $fail = 0 ] && echo "card check passed" || echo "card check FAILED"
exit $fail
