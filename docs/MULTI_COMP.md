# MULTI COMP on the effects DSP (MEG)

What the master effect MULTI COMP runs on the SWP30's effects DSP (MEG), as OS V1.22 loads it, and how the
emulator came to match the owner's RS7000 (`docs/OUTPUT_LEVEL.md` has the first measurements). Worked out
2026-11-02/03 with `tools/meg_dis.py` (a disassembler for `--swp-dump-meg` files) and `tools/meg_sim.cpp` (runs one
program region on a WAV, with the core's `step()` semantics). The program words are Yamaha's and stay out of the
repository; the description below is enough to follow the analysis.

## The program

MULTI COMP takes MEG region 2, steps `0C0`-`11F` (the map puts the regions at `000`, `09C`, `0C0` and `120`). The mixer
sends it the master bus in `m28`/`m29` (mixer output 12) and takes its output back from `m28`/`m29` (input 0x48/0x49,
to output 8). Switching the effect on changes only those routes, both at 0 dB.

1. **Input:** a DC blocker per channel (`0.997` pole).
2. **Crossover:** two one-pole low-passes in series per channel. LOW = LP(x) at about 155 Hz, MID = LP(x - LOW) at
   about 2 kHz, HIGH = x - LOW - MID. The three bands add back to the input.
3. **Detector, per band:** `|L| / 2` and `|R| / 2` (saturation mode 3 on a product with 0.5), the larger of the two,
   then an envelope `env += k * (level - env) / 16` with `k = 0.367` while rising (about 1 ms) and a release that
   speeds up the longer it falls (a ramp register restarts at 0.5 on every rise and grows by `1 + 0x20/32768` a
   sample; the release coefficient is `0.0242` times it). The conditional constant/t multiplier (`m1` source 2) picks
   attack or release, from the sign of `level - env` that a flag-latching step (bit 0x20) left (see "The cause").
4. **Gain, per band:** index = `0x600 + env * THRESHOLD`, read from a table the OS writes into the reverb RAM at
   `0x4000 + index` and the next word, interpolated by the index's fraction. `0x4000`-`0x4FFF` holds eight curves of
   0x200 entries: `0x4000` is flat (1:1), each next one has a higher ratio, all with the knee at index 1. The base
   `0x600` picks the fourth, which is 3:1 (gain = index^-2/3 above the knee). THRESHOLD is the constant THRESH OFST
   rewrites: `0x00E4` / `0x0047` / `0x0016` for -10 / 0 / +10 (10.1 and 10.2 dB apart); MID uses it times 1.12.
5. **Bands times gains, summed:** `16 * (w_LOW * LOW + w_MID * MID + w_HIGH * HIGH)`. LOW / MID / HIGH OFFSET set the
   weights in dB: at 0 / 0 / 0 they are `0x07FB` / `0x07FB` / `0x071C` (0 / 0 / -1 dB), and HIGH +10 is `0x167E`
   (+9 dB). The knobs read (raw - 128) / 2 (raw 168 is +20, not +10 as THRESH OFST). The knobs are the analog slots
   6 (THRESH), 14 (LOW), 22 (MID) and 7 (HIGH).
6. **Output shaper:** the sum indexes a second table at `0x5800` (2048 entries a side, mirrored below for negative
   values): a quarter sine, so `sin(pi/2 * x)`, small-signal gain pi/2 (+3.9 dB) and a soft limit at full scale. The
   result times 8/7 (+1.2 dB), saturated, is the output (one sample late). A dry-signal constant there is 0.

The tables are the reason `--swp-dump-meg` now also writes the reverb RAM (`DUMP.ram`) and the register files.

## What went wrong, and the cause

Two things, found one after the other with the owner's recordings:

1. **The band knobs were not at 0 in the emulator.** Only THRESH OFST had been turned; LOW / MID / HIGH sat where
   the OS had them (+5 / +2 / +2 dB of make-up), while the owner's unit was at 0 / 0 / 0. That was the "3 dB too
   much make-up". With the knobs at 0 the quiet rows match within 0.1 dB.
2. **The MID band hardly compressed.** CLIPBAND (one note per band) matched the emulator on the LOW and HIGH notes,
   but CLIPTEST's C3 (262 Hz) sits in the MID band, and there the unit compressed and the emulator did not. The MID
   envelope (step `0F9`) picks attack or release with `m1` source 2, two steps after the HIGH band's comparison at
   `0F7` latched its sign. With the sign visible on the next step (S-MU2000 item 29) the MID envelope followed the
   HIGH band's level: for a MID tone the HIGH level is tiny, so the MID envelope kept releasing.

**The rule (RS7000 patch 14 in the SWP30 core):** the multiplier's conditional first input sees the latched sign
three steps late, as the register files are written. LOW (`0ED`, nine steps after its latch) and HIGH (`101`) are
unaffected; MID now reads its own comparison. Branches keep the immediate sign: D-FILTER and LO-FI branch two steps
after a latch. On the RS7000 only MULTI COMP uses source 2 (all eight master effect types checked).

## Against the unit (2026-11-03)

The emulator, rendered at THRESH OFST -10 / 0 / +10 with LOW / MID / HIGH at 0, against the owner's analog takes
(gain over the dry take, rms dB over the rows above -40 dB):

| Take | before | now |
|---|---|---|
| CLIPTEST, -10 | 5.86 | **0.21** (max 0.84) |
| CLIPTEST, 0 | 4.36 | **0.18** (max 0.67) |
| CLIPTEST, +10 | 2.42 | **0.56** (max 1.49, the chord near the output's limit) |
| CLIPPANL (hard left), -10, loud rows | 6.46 | **0.52** (`meg_sim`) |
| CLIPBAND, -10 | 3.0 | **0.06** (`meg_sim`) |
| CLIPBAND, -10, HIGH +10 | 3.1 | **0.06** (`meg_sim`) |

The JIT and the interpreter give bit-identical output (`SMU2000_MEG_JIT=0`), and `swp_tests` "MEG conditional
multiplier source" checks the three-step rule on a small program.

**The release settles it (CLIPREL, 2026-11-03).** One other rule fitted the takes above as well: source 2 testing
the sign of the multiplier's own second input (the `level - env` it multiplies) instead of a latched flag. Then the
ramp that speeds the release up would never run. CLIPREL holds a chord per band while CC7 jumps from 127 (hard
compression) to 40; the owner recorded it with the effect off and with MULTI COMP at -10. Gain below its settled value
after each drop, averaged over the four drops of each block:

| | 20 ms | 30 ms | 50 ms |
|---|---|---|---|
| C3 chord (MID): unit / now / alternative | -2.8 / -2.9 / -7.0 | -1.1 / -0.8 / -5.1 | +0.1 / 0.0 / -2.4 |
| C1 G1 (LOW) | -1.8 / -1.0 / -4.6 | -0.1 / +0.1 / -2.4 | -0.3 / 0.0 / -0.6 |
| G7 C8 (HIGH) | -1.8 / -2.5 / -4.1 | -0.6 / -1.1 / -3.3 | +0.2 / 0.0 / -2.0 |
| C3 chord, two loud beats | -2.4 / -2.5 / -6.5 | -0.8 / -1.5 / -5.8 | -0.1 / -0.1 / -2.0 |

From 20 to 75 ms the rule in the core is 0.37 dB rms from the unit, the alternative 2.69 dB. (The first 10 ms are not
compared: the CC7 steps land up to 7 ms apart between the two takes.) So the flag is latched, read three steps late,
and the release ramp is real.

## How it was found

* `meg_sim` running region 2 on the emulator's own dry take reproduces the emulator's traced envelopes, band sum
  and output exactly, so changes to the chip's rules can be tried on a recording in seconds.
* The first fit (detector x 2 and 3 dB less level, 0.84 / 0.38 / 0.53) was made with the band knobs off 0, so it
  absorbed both faults; CLIPBAND's single notes separated them.
* Ruled out on the way: the curve tables (logged as the OS writes them: Q15 words, `0x7FFF` = 1.0 at `0x4600`,
  `0x18F8` = sin(pi/16) at `0x5900`), a stereo-sum detector (CLIPPANL), the crossover frequencies, a faster attack,
  the unknown instruction bit 0, the mixer levels around the effect.
* The FS1R's effect DSP (FSVR, a sibling chip) agrees with the core on the index, fraction, t and saturation modes;
  the S-MU2000 notes (items 24 and 29) gave the table format and the conditional source this builds on.

## Reproducing

```
rs7000_boot ... --key 4B@1320M+3000M --key 58@1360M+3M --pot 6=120@1370M --pot 6=88@1375M \
    --pot 14=120@1380M --pot 14=128@1385M --pot 22=120@1390M --pot 22=128@1395M --pot 7=120@1400M --pot 7=128@1405M \
    --max 1450000000 --swp-dump-meg mc.txt                  # MULTI COMP, -10 / 0 / 0 / 0; writes mc.txt and mc.txt.ram
python3 tools/meg_dis.py mc.txt 0c0 120                     # the region
g++ -O2 -std=c++17 -o meg_sim tools/meg_sim.cpp
meg_sim mc.txt mc.txt.ram dry.wav out.wav c0 120 63.7       # dry.wav: the emulator's output with the effect off
MEG_SIM_CONST=0f0=47,0fe=50,105=47 meg_sim ...              # THRESH OFST 0 instead
```

`meg_sim` follows the core, three-step rule included. Each `--pot` pair nudges the knob first so the OS takes the
value. `63.7` turns the emulator's 16-bit output (DAC >> 2) into the level the effect sees: the master bus enters the MEG
18.1 dB below the resampling scale.
