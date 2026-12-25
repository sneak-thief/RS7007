# SWP30 core: RS7000 changes to the vendored S-MU2000 code

This folder vendors the SWP30 core from [tarboh/S-MU2000](https://github.com/tarboh/S-MU2000) (BSD-3-Clause; see
`LICENSE` and `NOTICE.md`). The core derives from MAME's `swp30` by Olivier Galibert.

* `orig/` holds the upstream files exactly as fetched (upstream commit `21f09d2`, 2026-11-05).
* `src/mame/sound/` holds the files the build uses.

This README lists every difference between the two. Each change is marked `// RS7000 patch` in the source, with the
measurement behind it. To see them:

    diff -u --strip-trailing-cr orig/swp30.cpp src/mame/sound/swp30.cpp
    diff -u --strip-trailing-cr orig/swp30.h   src/mame/sound/swp30.h

| File | Status |
|---|---|
| `swp30_jit.cpp` (MEG effects-DSP JIT) | patched: 14 |
| `swp30.cpp` | patched: sound (1-8, 14, 16-18), build and debug (12-13, 15) |
| `swp30.h` | patched: declarations for 1, 7, 14, 17 and 18, memory interface (9-11) |

## What the base already contains: tarboh's changes to MAME's `swp30`

`orig/` is tarboh's modified core, not MAME's. It is byte-identical to upstream `src/mame/sound/` at commit `21f09d2`
(2026-11-05); the only core changes since the previous base (`4e06dca`, 2026-10-18) are the two filter glides
(items 40 and 41, ported as change 17 below). So everything tarboh fixed in MAME's `swp30` is in this build. He
documents those fixes in his repo's `doc/upstream.md`, items 1–41, and marks them `// S-MU2000:` in the source. Most
were measured against a real MU2000EX:

* **Voices**
  * zero-initialised state (4.1);
  * the voice-steal `abort()` (7);
  * 16-bit fetch at even positions (10);
  * compressed-sample loop and decoder fixes (12, 17, 19);
  * signed pitch clamp after the loop point (14);
  * reverse-sample interpolation order (35).
* **Pitch EG** (13): slots 0x0B / 0x10 and internal port 4. RS7000 change 8 corrects the readback format of
  this port.
* **Filter**: stage 2 uses its own resonance setting, not stage 1's (6). RS7000 changes 1–4 build on this.
  The cutoffs glide instead of jumping (40, 41): see change 17. RS7000 change 18 answers the readback ports the OS
  uses to pick the glide rates, and adds the volume glide.
* **Mixer**: attenuation in 1/32 steps (5), a MAME PR.
* **LFO**:
  * 6-bit step and centre 0x800 (4);
  * phase reset at key-on and triangle phase (15, 38).
* **Envelope**: release only on a real release (16).
* **MEG effects DSP**:
  * conditional skips (11);
  * end-of-program write flush (9);
  * saturation, rounding and mmode-0 fixes (18, 20, 21, 23, 30);
  * the multiplier input select (29);
  * branch t-writes (31);
  * idx / mw (26, 32);
  * reverb-RAM clear, map and absolute reads (8, 22, 24, 37);
  * LFO rewrite (25);
  * delay-write rounding (39).
* **Wave access**: sampling (0x7000 and 0x9000, item 27).
* **Outside this core:**
  * The CPU write wait (36) is in his `mu2000.cpp`; here it is an option (`--swp-write-wait-mu2000`, off).
  * Item 34 was reverted upstream. Item 3 (MEG DC) is investigated there but not fixed.

**Conflict to resolve: the LFO rate register (RS7000 change 6 against tarboh's item 4).**

| | Bit 13 is | Evidence |
|---|---|---|
| tarboh | the 6th step bit | MU2000EX: vibrato rate 76 writes `0x66xx` = step 38 = 6.43 Hz |
| RS7000 change 6 | a ×8 range bit | owner's RS7000: "Analog Bubble" writes `0x28` and wobbles at 10.5–10.8 Hz |

* Both are measurements of real hardware, and they cannot both hold for the same chip. The RS7000 has the SWP30B
  and the MU2000 the SWP30, so they may simply differ.
* Change 6's comment says the OS table "is only monotonic read this way". That argument is wrong: 00..1F then 24..3F
  increases steadily under tarboh's reading too. The 10.8 Hz measurement is the only evidence.
* Before relying on change 6, measure one more RS7000 voice with step codes 0x20–0x3F.

Unless noted, the sound changes (1-8) were calibrated against the owner's recordings and resamplings of a real
RS7000 (OS V1.22). Most were fitted to a single voice or pattern, as noted per change. They have not been checked
against MU2000 voices.

---

## Filter block (`filter_block`)

### 1. Cutoff coefficient (`update_cutoffs()`, new)

**Upstream:** `p1 = (0x101 + m) << e`, i.e. k, with k = ((0x101 + m) << e) / 65536.

**Now:**
* **The coefficient is 2k² (16.16).** The cutoff moves two octaves per exponent step.
  * Measured on "Saw 1 A" (LPF24, C3): with k alone, the knob swept half the range, and at -64 the filter stayed at
    ~290 Hz where the unit is silent.
* **The mantissa is bent** by k ×= (2^(m/256) · 257 / (257 + m))^0.35, a third of the way from linear to exponential.
  * Measured on TESTFILT (BPF12D, LPF24D, HPF24D): the resonant peaks now fall within 2 % of the unit's. The rms
    error in log frequency went from 0.049 to 0.017.
* **Stability clamps:**
  * Chamberlin stages are held at 0.97 × the limit F² + 2qF = 4.
  * One-pole stages are held at 1.0.
* **When it runs:** on writes to filter 1 a, filter 2 a and b, and when the LFO offset changes (change 7).

### 2. Modes 3 / 7 / b / f: resonant Chamberlin stages

**Upstream:** these modes are order-2 IIR filters. That code is removed.

**Now:**
* These modes are resonant Chamberlin stages, like 1 / 5 / 9 / d. Bits 15:14 select the output L / B / H / N.
* **As filter 2,** the stage is fed from the block's input, not from filter 1.
* **The block's output is the sum of the two filters,** with no dry path:

      out = level(slot 01) · filter 1 + level(slot 03) · filter 2

* The OS V1.20 filter types depend on this:
  * HPF12 = 8 + b, BPF6 = 0 + 7 and BEF6 = 0 + f, each with filter 1 muted (slot 01 = ff);
  * the Dual and "+" types use both filters at full level.
* **Measured:** before the change HPF12 was ~27 dB too quiet with its cutoff stuck near 7 kHz, and BPF6's cutoff did
  not move. The summed mean difference is now HPF12 49 → 0.8 dB and BPF6 212 → 3.4 dB.
* The Chamberlin code is now a shared `cham()` lambda, used by both stages.

### 3. Mode e, filter 2: double shift

`x1` is already in the 16.6 scale in filter 2, but upstream shifted it by `<< 6` again. The shift is removed.

### 4. Output saturation

**Upstream:** −0x400000 .. 0x3FFFFF.

**Now:** ±2²³ (−0x800000 .. 0x7FFFFF): 24 bits signed, 12 dB above a full-scale input, like the IIR1 block after it.

**Measured** (TESTFILT, BPF12D, resonance +20 and above):
* The unit hard-clips there, and this reproduces its clip level within 0.1 dB.
* The total per-step mismatch went from 317 to 156.

## Voice EQ (`iir1_block::step`)

### 5. One second-order section

**Upstream:** two chained first-order sections.

**Now:** the six registers are one direct-form-I biquad:

    y0 = b0·x0 + b1·x1 + b2·x2 + a1·y1 + a2·y2        (all coefficients 3.13, output clamped to 24 bits)

| Coefficient | Slot | Member |
|---|---|---|
| b0 | 0x24 | `m_a[0][0]` |
| b1 | 0x20 | `m_a[0][1]` |
| b2 | 0x22 | `m_b[0]` |
| a1 | 0x26 | `m_b[1]` |
| a2 | 0x28 | `m_a[1][1]` |
| unused | 0x2A | `m_a[1][0]` |

**Found by running the OS's own EQ-coefficient routine** (RAM `0x8C17D9BC`) on the emulated CPU:
* The "Thru" type writes 0x1000 to slot 0x24 only.
* Boost 6 / 12 / 18 dB write 0x2000 / 0x4000 / 0x7FFF to it.
* With 0 dB of gain, b1 = −a1·b0 and b2 = −a2·b0, a flat response as it should be.

**Why it matters:** with upstream's reading, "Saw 1 A" put a pole outside the unit circle. The voice saturated, with
distortion and clicks.

## LFO (`lfo_block`)

### 6. Rate register: bit 13 is a range bit

**Upstream:** a 6-bit step, `(data >> 8) & 0x3f`.

**Now:** `step = bit13 ? (bits 12-8 & 0x1f) << 3 : bits 12-8 & 0x1f`.

* The OS's speed table (flash `0x30FDBC`) runs 00..1F and then 24..3F. It only increases steadily when read this way.
* **Measured** on "Analog Bubble": its rate is written as 0x28, i.e. step 64 = 10.8 Hz. The unit wobbles at
  10.5–10.8 Hz; upstream ran it at 6.7 Hz.

### 7. LFO → filter cutoff (new)

* **The new method:** `lfo_block::get_filter(depth)` returns −(state × depth) >> 10, with the 12-bit LFO state.
* **Depth:** slot 0x0B bits 6–0 (the high byte stays the pitch-EG rate).
* **Applied:** once per sample in the voice loop, through `filter_block::set_lfo_offset()`. The offset is added to
  the 11-bit cutoff field of both stages, so it only pulls the cutoff down.
* **Measured** on "Analog Bubble" (C2 / C3):

  | | Emulator | Unit |
  |---|---|---|
  | Cutoff swing | 2.22 / 2.37 octaves | 2.31 / 2.49 octaves |
  | Median brightness | 680 / 1014 Hz | 689 / 938 Hz |

  The wobble's shape correlates 0.99 with the unit's. Upstream ignored the depth.
* **Open:** only that one voice was measured, so the scale and the one-sided direction rest on it.

## Pitch envelope readback

### 8. Internal port 4: offset binary

**Upstream:** `m_peg_cur & 0x3fff` (two's complement).

**Now:** `(m_peg_cur + 0x2000) & 0x3fff`. 0x2000 means no offset.

**Why it matters:** in portamento (Fingered and Full-time) on mono parts, the OS reads the old voice's value and
starts the new voice from it (RAM `0x8C1798A2`). With two's complement, an offset of 0 came back as −8 octaves, and
the note turned into noise.

### 16. Pitch EG: slot 0x0B bit 15 is a ×4 speed bit

**Upstream (S-MU2000):** the pitch EG steps through the volume EG's table 16 steps down (a quarter of the speed),
tuned on MU2000 voices.

**Now:** with bit 15 of slot 0x0B set, the table is used as it is (four times faster); without it, 16 steps down as
before. OS V1.22 sets bit 15 on every pitch-EG rate it writes (`0xC8xx`, `0xBBxx`, `0xA3xx`, `0x8Bxx`, `0x80xx`,
`0xFFxx`).

**Measured** (owner's RS7000 resampling, TriSineA, PEG ATTACK 0 / 10 / 20 / 30 / 63 = rates `0x48` / `0x3B` /
`0x23` / `0x0B` / `0x00`, start -199 cents): the climbs take about 11 / 89 / 711 / 1962 ms, and the ten pitch curves
(C1 and C3 at each setting) match within 0.3 cents rms, from 53 cents with 16 steps down. RS7007 `docs/PEG.md`.

**Open:** whether the MU2000's OS writes bit 15 too. If it does, S-MU2000's -16 would want a second look.

## Filter glide

### 17. Upstream's cutoff glides (items 40 and 41), on top of changes 1 and 7

**Upstream** (`dd74bfd`, `21f09d2`, measured on a MU2000EX):
* A write to filter 1's cutoff (slot 00, 11 bits) glides there by (8+m) << (e+2) / 65536 per sample, with e.m (fp 4.3)
  the top 7 bits of slot 01. The MU2000's OS picks the code from the size of the change, so the cutoff arrives within
  its 10 ms tick (table 0x1E58D6 in v2.01). At key-on the cutoff starts from the written value.
* Filter 2 (slot 02) glides at 1.5 times the rate in slot 03's top 7 bits. Its cutoff 0 sits 0x800 below 0, and
  while below 0 the stage is off when its mode bits are 0 too.
* The gliding values are `m_filter_cur` / `m_filter2_cur`; the state version is 17.

**Here:** the same glides. Instead of upstream's `filter_p1()` the coefficients still come from `update_cutoffs()`
(changes 1 and 7), now from where the glide is (`m_cut1_now`, `m_cut2_now`, recomputed only when the integer cutoff
moves), with the LFO offset on top. `swp30_port.cpp` saves the chip at state version 17, and Machine's state is
version 2.

**What the RS7000 does:** the OS writes a glide code to slot 01 and one to slot 03 before each cutoff change, each
picked from the distance between where that filter's cutoff is now (internal ports 2 and 3, see change 18) and the new
value, from the same table (flash `0x30FABC`). With the rate above, every entry of that table arrives in about 7–12 ms,
so the RS7000 aims for the same 10 ms as the MU2000. Until change 18 the ports read 0, the OS saw every cutoff at the
top, picked codes 71–97 for far bigger distances, and each change arrived in about 0.1–1 ms instead.

**Open:** filter 2's 1.5 times is tarboh's MU2000 measurement and is kept; the RS7000 picks filter 2's code from the
same table as filter 1's, which would suggest the same rate. A held note at full resonance with fast cutoff knob moves,
recorded on the unit, would settle both the glide time and this factor.

### 18. The readback ports for the glides (internal ports 1, 2, 3) and the volume glide

**Upstream:** internal ports 0, 4 and 6 are answered; any other port reads 0.

**RS7000** (OS V1.22 in the emulator; `docs/GLIDES.md` in RS7007 has the traces): before a volume or cutoff change the
OS selects port 1 / 2 / 3 of the voice (slot 01's register 0x0E = `0x100` / `0x200` / `0x300` + voice) and reads the
value twice (register 0x0F). Answering fixed values instead of 0 moves the OS's choice of glide code exactly as if
the voice were at that position:
* **ports 2 and 3:** filter 1's / filter 2's cutoff where the glide is now, inverted: the OS takes 2047 − (value >> 3);
* **port 1:** the global volume (slot 09's low byte) where it is now, as a 14-bit attenuation like port 0's envelope
  level: the OS compares bits 6..13 with the new volume.

Port 1 also shows that **the global volume glides**: the OS writes a 4-bit code, picked from the distance by a second
table (flash `0x30FCBC`), to slot 05's bits 8..11 (it writes 0x80 and 0xC000 there too, purpose unknown).

**Here:** ports 1–3 give the gliding values (`m_filter_cur`, `m_filter2_cur`, the new `m_glo_cur`), and the global
volume glides to a newly written value at 2^(code−8) of the 14-bit attenuation per sample, from the written value at
key-on. That rate is **inferred**, not measured: it makes every entry of the OS's table arrive in about 5–9 ms, as the
filter table does with its measured rate. Code 0 (never written by the RS7000) keeps the old jump. Bit 15 of port 1 is
not known and reads 0. State version 18 (`swp30_port.cpp`; Machine state version 4, which still loads 2 and 3).

**Effect:** cutoff changes now glide for about 10 ms (codes 47–77 instead of 71–97 on the same knob sweep), and
volume changes (the track VOLUME knob, expression) glide instead of stepping.

## Effects DSP (MEG)

14. **The multiplier's conditional first input sees the sign three steps late.** tarboh's item 29 makes m1 source 2
    take t when the last flag-latching step (bit 0x20) was negative and the constant otherwise, with the sign
    visible on the next step, as his branches (item 11) use it. MULTI COMP needs it three steps late, as the register
    files are written: its MID envelope chooses attack or release two steps after the HIGH band's comparison, so
    with the immediate sign the MID band followed the HIGH band's level and hardly compressed.
    * **Now:** `decode_program()` resolves, for each source-2 step, the latching step it reads (the latest one at
      least three steps back, wrapping to the previous sample); each latching step stores its sign in
      `m_meg_flag_hist`. Branches still use the immediate sign: D-FILTER and LO-FI branch two steps after a latch.
    * **All three paths:** `step()`, `run_program()` and both JIT backends (x86-64, AArch64). The JIT check
      (`SMU2000_MEG_JIT_CHECK=1`) compares the history too.
    * **Measured** (owner's RS7000, OS V1.22, analog outputs; RS7007 `docs/MULTI_COMP.md`): the CLIPTEST, CLIPPANL
      and CLIPBAND takes through MULTI COMP agree within 0.2-0.6 dB rms, from 3.4 / 2.8 dB rms at threshold -10 / 0;
      CLIPREL's gain recovery (0.37 dB rms) rules out testing the sign of the multiplied value instead.
    * On the RS7000 only MULTI COMP uses source 2 (all eight master effect types checked); on the MU2000 too
      (tarboh's item 29). A program that skips a latching step with a branch and then reads source 2 would see that
      step's previous sign; none does.

## Memory interface (`swp30.h`)

9. **`set_sample_ram_at(base, word_base, bytes)`:** sample RAM at a word address the caller chooses. Upstream's
   `set_sample_ram` hard-codes 0x1000000.
10. **`set_sample_ram_view(base, word_base, words, keep)`:** an overlay whose index is ANDed with `keep`, so that
    words 0x400 apart alias when bit 10 is cleared.
    * The OS's sample-RAM size probe needs this to see each SIMM size.
    * It needed a matching optional `keep` argument in our `compat/mamecompat.h` `set_overlay`.
11. **`wave_dword_r(addr)` / `wave_dword_w(addr, data)`:** 32-bit CPU access to the wave memory. It is used by the
    RS7000's wave-memory port in IC57 (the "SSI").
18. **`set_sample_ram_dirty_map(map)`** (from the A-Series): a byte per 16 KiB of the sample RAM is set when the chip or
    the CPU writes there (`set_overlay_dirty_map` in `compat/mamecompat.h`), so that the plug-in can keep a copy of the
    sample memory up to date and save a project without holding the machine while all of it is copied. No sound change.

## Build and debug only

12. **Native effects compiled out.** Both `if(m_native) { ... }` blocks are wrapped in `#if SWP30_NATIVE_FX`, set
    to 0. They are the MU2000-specific C++ effects layer, which is not vendored here. The chip's own MEG DSP runs the
    firmware's effect microcode instead.
13. **Debug options:**
    * `WTRACE_LEN` sets the length of the `WTRACE` register-trace window (it was fixed at 30000 samples).
    * `SWP_WLOG` logs each wave-memory access session.
    * `<cmath>` and `<cstdlib>` are included.
15. **`dump_meg` writes the registers and the reverb RAM:** after the program, constants, map and mixer, the r, m
    and t registers, and the reverb RAM as raw 16-bit words to `PATH.ram` (RS7007 `tools/meg_dis.py`,
    `tools/meg_sim.cpp`).

---

## Refreshing from upstream

1. Fetch the three files into `orig/`.
2. Reapply the patches above to copies in `src/mame/sound/`. Start from the diffs of the current files, since every
   change is marked `RS7000 patch`.
3. Rebuild. `swp_tests` must stay green; it covers filter headroom, pitch EG readback, LFO rate and filter depth, and
   the big-endian wave image, and the MEG's conditional multiplier source (14) and the pitch EG's speed bit (16). Set `SMU2000_MEG_JIT=0` to test the interpreter path as well.

Changes 1–8, 14 and 16 change the sound and are candidates to offer upstream (17 is upstream's own). Check them against MU2000 voices first, especially
1 and 5.

More detail: `docs/FILTERS.md`, `docs/SWP30_MEMORY.md`, `docs/S-MU2000_COMPARISON.md`, and README_STATUS.md
("Filter cutoff and headroom", "Portamento on mono parts", "Voice LFO", "Filter types of OS V1.20", "Filter saturation",
"Cutoff curve between octaves").
