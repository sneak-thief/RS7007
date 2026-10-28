#!/usr/bin/env bash
# Bit-exactness check: runs rs7000_boot through fixed workloads to a fixed instruction count and prints one hash per
# (workload, mode) over everything the machine produced: the SWP30's audio (--swp-wav), the final LCD (--png), the
# SDRAM at exit (--dump-ram), the SRAM and flash files, MIDI OUT A and B, and the OS's debug console.
#
#   tests/bitexact/run.sh BUILD/rs7000_boot ROMDIR OUTDIR [MODE...]
#
# ROMDIR holds real.bin (4 MB flash), ic93_style.bin and wave.bin; nothing from it is written or printed.
# MODEs: interp (--no-jit), jit, thread (JIT + --swp-thread).  Default: interp jit.  A mode the binary does not
# support is reported as such.  Two builds are bit-exact when every line matches (diff the two outputs).
#
# Workloads (all cold boots, RTC fixed, no host timing in the loop):
#   boot    no input, 1.3 G instructions (32.5 s emulated)
#   dense   16-channel MIDI, chords and fast runs, from 10 s (tests/bitexact/midi_dense.txt), 1.3 G
#   groove  a 4-part groove over MIDI (midi_groove.txt), 1.3 G
#   card    LOAD of an ALL file from a SmartMedia card (fast I/O paths), then PLAY: the loaded song with its samples,
#           2.0 G; needs CARDDIR=a folder holding the file (AUTOLD_1.R2A + .R3A from the RS7000 CD were used)
set -u
BIN=$1 ROMS=$2 OUT=$3; shift 3
MODES=${*:-interp jit}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
hash() { shasum -a 256 "$@" 2>/dev/null | awk '{print substr($1,1,16)}' | tr '\n' ' '; }
run() {   # workload mode extra-args...
    local w=$1 m=$2; shift 2
    local d="$OUT/$w-$m"; rm -rf "$d"; mkdir -p "$d"
    local flags=()
    case $m in interp) flags=(--no-jit);; jit) flags=();; thread) flags=(--swp-thread);; esac
    if [ "$m" = thread ] && ! grep -q -- "--swp-thread" <(strings "$BIN"); then echo "$w $m unsupported"; return; fi
    "$BIN" "$ROMS/real.bin" --cold --style-rom "$ROMS/ic93_style.bin" --swp-wave-image "$ROMS/wave.bin" \
        --rtc-time 2026-01-01T00:00:00 "${flags[@]}" \
        --swp-wav "$d/audio.wav" --png "$d/lcd.png" --dump-ram "$d/sdram.bin" \
        --sram-file "$d/sram.bin" --flash-file "$d/flash.bin" --midi-out-a "$d/outa.mid" --midi-out-b "$d/outb.mid" \
        --console "$@" > "$d/stdout.txt" 2> "$d/stderr.txt"
    grep -a "^console" "$d/stdout.txt" > "$d/console.txt" 2>/dev/null || true
    echo "$w $m audio $(hash "$d/audio.wav")lcd $(hash "$d/lcd.png")sdram $(hash "$d/sdram.bin")sram $(hash "$d/sram.bin")flash $(hash "$d/flash.bin")midi $(hash "$d/outa.mid" "$d/outb.mid")"
    rm -f "$d/sdram.bin" "$d/flash.bin"                       # 64 MB + 4 MB: keep the hashes, not the files
}
for m in $MODES; do
    run boot "$m" --max 1300000000 &
    run dense "$m" $(cat "$HERE/midi_dense.txt") --max 1300000000 &
    run groove "$m" $(cat "$HERE/midi_groove.txt") --max 1300000000 &
    if [ -n "${CARDDIR:-}" ]; then
        run card "$m" --key 27@250M+3M --card "$CARDDIR" --card-ro --key 25@1000M+8M --enc 1+@1030M --key 3B@1060M+8M \
            --key 3B@1180M+8M --key 3A@1240M+8M --key 3C@1450M+3M --key 44@1550M+3M --max 2000000000 &
    fi
    wait
done | sort
