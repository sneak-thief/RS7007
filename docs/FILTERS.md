# Filter types

The RS7000's track filter runs on the SWP30's two-stage filter block. The OS turns each filter type into two stage
modes and two levels. The emulator's model of those modes is checked against the owner's recordings of the real unit.

## How the OS sets up a type (OS V1.22)

* **Names:** flash `0x383E98`. The UI's type number indexes the map at flash `0x38020D`. The map gives a row of the
  5-byte table at flash `0x32CAE0`:
  * byte 0: stage 1 mode (high nibble of slot 00);
  * byte 1: stage 2 mode (slot 02);
  * byte 3: low byte of slot 01;
  * byte 4: low byte of slot 03.
* **The track's type:** the UI number is at `0x8C520C00 + 0x52 × track + 0x4B`. The FILTER TYPE button steps
  through the first seven, BYPASS to BEF12.
* **The cutoff:** both stages take the knob's 11-bit value. Stages that would become unstable are clamped at the top:
  * fixed-q stages and the one-pole stage at `0x780`;
  * resonant stages at `0x7C0`.

  BPFw has two cutoffs of its own: stage 1 above the knob and stage 2 below it.

| Type | Stage 1 | Stage 2 | Slot 01 / 03 low byte |
|---|---|---|---|
| LPF24D | 1 resonant LP | 1 resonant LP | ff / 00 |
| LPF24A | 1 resonant LP | 0 LP | ff / 00 |
| LPF18, LPF18s | 2 one-pole LP | 1 resonant LP | ff / 00 |
| LPF12 | 1 resonant LP | 8 HP at `0x305` (DC block) | ff / 00 |
| LPF6 | 2 one-pole LP | 8 HP at `0x305` | ff / 00 |
| HPF24D | 9 resonant HP | 9 resonant HP | ff / 00 |
| HPF12 | 8 HP | **b** | ff / 00 |
| BPF12D | 5 resonant BP | 5 resonant BP | ff / 00 |
| BPFw | 0 LP | 8 HP | ff / 00 |
| BPF6 | 0 LP | **7** | ff / 00 |
| BEF12 | d resonant notch | d resonant notch | ff / 00 |
| BEF6 | 0 LP | **f** | ff / 00 |
| Dual / "+" types | various | **3 / 7 / b / f** | 00 / 00 |
| BYPASS | 1 | 8 | 00 (dry) / ff (filter off) |

## The modes added for OS V1.22

Modes 3, 7, b and f (bits 13 and 12 set) were read as order-2 IIR filters (from MAME). With the OS's values that
reading went wrong in two ways:
* HPF12 came out about 27 dB too quiet, with its cutoff stuck near 7 kHz.
* BPF6's cutoff did not move.

What fits the recordings is a different reading:
* These modes are **resonant Chamberlin stages**, like 1, 5, 9 and d. Their output is L, B, H and N in turn.
* As filter 2, the stage is **fed by the block's input**, not by filter 1.
* The block's output is then **the sum of the two filters**:
  * filter 1 at the slot-01 level;
  * filter 2 at the slot-03 level;
  * no dry signal.

HPF12, BPF6 and BEF6 set slot 01 to ff. That mutes filter 1, so they are a single 12 dB/oct HP, a single 6 dB/oct BP
and a single notch. The Dual and "+" types set slot 01 to 00, so they get both filters side by side, as their names
say.

## Checked

The owner recorded each type on the RS7000: C3 on a saw voice, with cutoff at -64, -32, 0, +32 and +63 and resonance
at the centre, then -64 and 0 with resonance at -64. `flt2`'s tools rendered the emulator for the same types and
settings, with the register values the OS writes. They compared every harmonic up to the 40th, each relative to the
unfiltered saw.

The table shows the mean difference in dB, over harmonics above the noise floor, summed over the 7 settings.

"Before" is the owner's own recording of the emulator (pkg32); "now" is this build's render.

| Type | Before | Now | Remaining |
|---|---|---|---|
| HPF12 | 49 | **0.8** | |
| BPF6 | 212 | **3.4** | mostly the noise floor at -64 |
| HPF24D | 12.5 | 4.7 | +63 only: below |
| BPF12D | 4.6 | 9.6 | the emulator's noise floor at -64 (about -100 dB where the unit is at -120); 0.1–0.8 at the other settings |
| LPF24A, LPF18, LPF18s, LPF12, LPF6, BPFw, BEF12 | 0.5–13 | 0.7–8 | stage modes unchanged; the differences are the noise floor at the lowest cutoffs |

## Saturation at high resonance (TESTFILT)

The owner resampled pattern TESTFILT on both the unit and the emulator. Track 1 plays C3 on a saw voice with BPF12D,
one note per bar. CC 71 sets the resonance (-64, -40, -20, 0, +20, +40, +63) and CC 74 the cutoff (-64, -50, -40, -30,
-20, 0, +10, +20, +30, +40, +50, +63): 84 steps.

* **The OS's side:** resonance -64 and -40 give the same register value (`b` = 0x01), and so do +40 and +63
  (0xF9). Cutoffs +20 to +40 are held at the top value. CC 74 = 127 wraps the cutoff round to the bottom, on the unit
  as in the emulator.
* **Low resonance:** at -64 to 0 the emulator already matched, within 0.1 to 2 dB per harmonic.
* **Resonance +20 and above:** the unit's output is hard-clipped. Its waves are flat-topped, with odd harmonics only
  25 dB below the fundamental at cutoff -30.
* **The fix:** the filter block now saturates at 24 bits signed (±2^23 in the 16.6 scale, 12 dB above a full-scale
  input), as the IIR1 block after it does. It used to keep 2^25.
  * The clip level matches the unit's to within 0.1 dB.
  * The clipped steps match within 0.1 dB.
  * Trying other levels: 2^23.15 or more leaves cutoff -30 clean, and 2^22 clips steps the unit plays clean.

Sum of the 84 per-step mean differences (dB, harmonics 1 to 30 above -110 dB): **317 before, 156 now**. What remains:
* **Cutoff -20 at resonance +20:** the emulator's peak is a little over the limit, while the unit's stays just under
  it. The emulator therefore clips lightly there, and the unit doesn't (14 dB). The harmonic levels agree, so the
  difference is in their phases.
* **Cutoff 0 to +50 at resonance +20 and above:** the resonant peak falls about one harmonic higher than on the unit
  (for example the 9th instead of the 8th at +10, with resonance +40). The emulator also clips some of these steps
  where the unit doesn't (4 to 10 dB).

In the 11-type set, only two results moved: BPF12D at +63 (0.5 → 2.6) and HPF24D at +63 (4.3 → 5.4). There, peaks
near the top of the range now touch the limit. "Saw 1 A" (LPF24) changes only at +63, by under 1 dB.

## Cutoff curve between octaves (TESTFILT with LPF24D and HPF24D)

The owner repeated TESTFILT with LPF24D and HPF24D, on the unit and the emulator, at C2 (131 Hz). The emulator reads
`TESTFILT.R2P` with the 84 notes changed from C3 to C2.

* **Saturation:** the ±2^23 output limit above helps here as well.
* **Where the resonant peak falls:** estimated by interpolating the harmonic envelope, and the same on all three
  types and at every resonance.
  * On the octave points of the cutoff field it is exact (a = 0x6F8: ratio 1.000).
  * Between them the unit's peak is lower: 0x638 0.975, 0x698 0.935, 0x762 0.90, 0x7C8 0.98.
  * So the mantissa does not move k in a straight line between octaves. Bending k by
    (2^(m/256) ÷ ((257 + m) / 257))^0.35 (a third of the way from linear to exponential) puts the peaks within 2 % on
    average. The rms error in log frequency goes from 0.049 to 0.017. 0.3 and 0.4 fit equally well; 0.6 and 1.0 are
    worse.

Sum of the 84 per-step mean differences (dB):

| Sweep | pkg35 (the owner's emulator recording) | 2^23 limit | + cutoff curve |
|---|---|---|---|
| BPF12D, C3 | 314 | 156 | **99** |
| LPF24D, C2 | 490 | 177 | **124** |
| HPF24D, C2 | 252 | 141 | **87** |

In the 11-type set every result improves or stays the same, except LPF18 at -64. That step sits at the emulator's own
noise floor (about -100 dB, where the unit is at -120).

What remains:
* **LPF24D at cutoff -40, resonance +20 and above (about 6 dB):** the clipped spectra differ in detail.
* **Resonance +40/+63 at cutoffs -20, +10, +40 and +50 (3 to 8 dB):** light clipping on one side and not on the other,
  and peaks that are still a few percent off.
* **Recording level:** in the LPF24D / HPF24D session the unit's recordings were 12 dB above the emulator's. 6 dB of
  that was the emulator's output level, fixed since ("Level" below). The rest came from that session's settings: the
  unit's clip level in it is 6 dB above the BPF12D session's.

Not settled:
* **HPF24D at +63:** the unit gives a flat, very quiet floor (-70 dB). The emulator gives a little more of the lowest
  harmonics (about -49 dB at the fundamental). It is a precision effect of the chip at the top of the range, not
  modelled.
* **Not recorded:** BEF6, the Dual types, LPF+BPF, LPF+HPF, HPF+BPF and BPF12s. The summing rule comes from
  the table and from HPF12 and BPF6.
* **Level:** fixed (2026-10-18). The emulator's output was exactly 6.0 dB below the unit's (owner's resampling of TriSineA at C2 / C3 / C5 with filter, effects and EQ off). The 16-bit output is now taken one bit higher, and the levels agree within 0.1 dB. The comparisons above were made relative to the output level, so they are unaffected. The outputs got their 6 dB of headroom back on 2026-11-02: resampling keeps this scale, the outputs are 6 dB lower and clip only at the chip's DAC limit, as the unit's analog outputs do (`docs/OUTPUT_LEVEL.md`).

`swp_tests` "filter modes 3/7/b/f" checks HPF12 at two cutoffs, BPF6 at its centre, and the parallel sum.
