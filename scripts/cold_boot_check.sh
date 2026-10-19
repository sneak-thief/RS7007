#!/bin/sh
# Regression check for the real-dump cold boot (needs the owner's dumps, which are not part of the project).
#   scripts/cold_boot_check.sh BUILD/rs7000_boot real.bin ic93_style.bin [wave.bin]
# Without the wave ROM: 120 M instructions, console checks only.  With it: 460 M instructions and key presses:
# EDIT/ENTER closes the "Backup Battery Low" dialog (the panel scanner keeps running, the MIDI transmit queue
# drains), then KEYBOARD (0x00) and TRACK 1 / K (0x08) must make the SWP30 produce sound (peak > 1000) that is
# not white noise (median spectral flatness < 0.09; a byte-scrambled wave ROM gives ~0.13; the correct ROM gave ~0.01 before the
# voice EQ / filter changes and ~0.057 with this build: that waveform is itself noisy, so the limit sits between the two).
# The flatness check needs python3 with numpy and is skipped without it.
set -u
exe=${1:?rs7000_boot}; flash=${2:?4 MB flash image (IC37 + IC79)}; style=${3:?IC93 image}; wave=${4:-}
out=$(mktemp); wav=$(mktemp --suffix=.wav)
if [ -n "$wave" ]; then
    "$exe" "$flash" --cold --style-rom "$style" --swp-wave-image "$wave" --swp-wav "$wav" --max 460000000 --key 27@250M+3M --key 00@330M+3M --key 08@360M+30M > "$out" 2>&1
else
    "$exe" "$flash" --cold --style-rom "$style" --max 120000000 > "$out" 2>&1
fi
fail=0
need() { if grep -q -F -- "$1" "$out"; then echo "  ok   $1"; else echo "  FAIL missing: $1"; fail=1; fi; }
need "RMSX firmware"
need "init EMIDOS"
need "AIEB1 is not exist"
need "[main] Init MIDI work"
need "start cns_task"
need "[main] Bye!"
need "CNS >"
need "LCD: initialised=1 display_on=1"
need "stopped: instruction budget"       # not an exception / illegal-instruction stop
need "unmapped: 0 reads, 0 writes"
if [ -n "$wave" ]; then
    scans=$(sed -n 's/.*key scans \([0-9]*\).*/\1/p' "$out" | head -1)
    midi=$(sed -n 's/.*SCIF1 31250 baud, \([0-9]*\) bytes out.*/\1/p' "$out" | head -1)
    if [ "${scans:-0}" -gt 9000 ]; then echo "  ok   panel scanner kept running (key scans $scans)"; else echo "  FAIL key scans ${scans:-?} (scanner stalled)"; fail=1; fi
    if [ "${midi:-0}" -gt 100 ]; then echo "  ok   MIDI transmit queue drains ($midi bytes out)"; else echo "  FAIL MIDI bytes out ${midi:-?}"; fail=1; fi
    need "key 27 up at insn"
    need "key 08 up at insn"
    peak=$(sed -n 's/.*SWP30: reg reads.*peak=\([0-9]*\).*/\1/p' "$out" | head -1)
    if [ "${peak:-0}" -gt 1000 ]; then echo "  ok   sound: SWP30 output peak $peak"; else echo "  FAIL SWP30 output peak ${peak:-?} (no sound)"; fail=1; fi
    if python3 -c "import numpy" 2>/dev/null; then
        flat=$(python3 - "$wav" <<'PY'
import sys, wave, numpy as np
w = wave.open(sys.argv[1]); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, w.getnchannels()).mean(1)
nz = np.nonzero(np.abs(x) > 200)[0]
if len(nz) == 0: print('nan'); sys.exit()
seg = x[nz[0]:nz[-1] + 1]; seg = seg - seg.mean(); N = 4096; fl = []
for i in range(len(seg) // N):
    P = np.abs(np.fft.rfft(seg[i * N:(i + 1) * N] * np.hanning(N))) ** 2 + 1e-9
    fl.append(np.exp(np.log(P).mean()) / P.mean())
print('%.3f' % (np.median(fl) if fl else float('nan')))
PY
)
        if python3 -c "import sys; sys.exit(0 if float('$flat') < 0.09 else 1)" 2>/dev/null; then echo "  ok   sound is tonal (spectral flatness $flat)"; else echo "  FAIL sound looks like noise (spectral flatness $flat): wave ROM byte order?"; fail=1; fi
    else
        echo "  skip tonality check (no python3/numpy)"
    fi
fi
rm -f "$out" "$wav"
[ $fail -eq 0 ] && echo "cold boot: all good" || echo "cold boot: FAILED"
exit $fail
