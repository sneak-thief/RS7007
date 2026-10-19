# SWP30 core: RS7000 changes to the vendored S-MU2000 code

This folder vendors the SWP30 core from [tarboh/S-MU2000](https://github.com/tarboh/S-MU2000) (BSD-3-Clause; see
`LICENSE` and `NOTICE.md`). The core derives from MAME's `swp30` by Olivier Galibert.

* `orig/` holds the upstream files exactly as fetched (upstream commit `3d141eed`, 2026-10-15).
* `src/mame/sound/` holds the files the build uses.

This README lists every difference between the two. Each change is marked `// RS7000 patch` in the source, with the
measurement behind it. To see them:

    diff -u --strip-trailing-cr orig/swp30.cpp src/mame/sound/swp30.cpp
    diff -u --strip-trailing-cr orig/swp30.h   src/mame/sound/swp30.h

| File | Status |
|---|---|
| `swp30_jit.cpp` (MEG effects-DSP JIT) | unchanged |
| `swp30.cpp` | patched: sound (1-8), build and debug (12-13) |
| `swp30.h` | patched: declarations for 1 and 7, memory interface (9-11) |

## What the base already contains: tarboh's changes to MAME's `swp30`

`orig/` is tarboh's modified core, not MAME's. It is byte-identical, apart from line endings, to the current upstream
`src/mame/sound/` (re-checked 2026-10-19 at commit `4e06dca`, 2026-10-18). So everything tarboh fixed in MAME's
`swp30` is in this build. He documents those fixes in his repo's `doc/upstream.md`, items 1–39, and marks them
`// S-MU2000:` in the source. Most were measured against a real MU2000EX:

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

## Memory interface (`swp30.h`)

9. **`set_sample_ram_at(base, word_base, bytes)`:** sample RAM at a word address the caller chooses. Upstream's
   `set_sample_ram` hard-codes 0x1000000.
10. **`set_sample_ram_view(base, word_base, words, keep)`:** an overlay whose index is ANDed with `keep`, so that
    words 0x400 apart alias when bit 10 is cleared.
    * The OS's sample-RAM size probe needs this to see each SIMM size.
    * It needed a matching optional `keep` argument in our `compat/mamecompat.h` `set_overlay`.
11. **`wave_dword_r(addr)` / `wave_dword_w(addr, data)`:** 32-bit CPU access to the wave memory. It is used by the
    RS7000's wave-memory port in IC57 (the "SSI").

## Build and debug only

12. **Native effects compiled out.** Both `if(m_native) { ... }` blocks are wrapped in `#if SWP30_NATIVE_FX`, set
    to 0. They are the MU2000-specific C++ effects layer, which is not vendored here. The chip's own MEG DSP runs the
    firmware's effect microcode instead.
13. **Debug options:**
    * `WTRACE_LEN` sets the length of the `WTRACE` register-trace window (it was fixed at 30000 samples).
    * `SWP_WLOG` logs each wave-memory access session.
    * `<cmath>` and `<cstdlib>` are included.

---

## Refreshing from upstream

1. Fetch the three files into `orig/`.
2. Reapply the patches above to copies in `src/mame/sound/`. Start from the diffs of the current files, since every
   change is marked `RS7000 patch`.
3. Rebuild. `swp_tests` must stay green; it covers filter headroom, pitch EG readback, LFO rate and filter depth, and
   the big-endian wave image. Set `SMU2000_MEG_JIT=0` to test the interpreter path as well.

Changes 1–8 change the sound and are candidates to offer upstream. Check them against MU2000 voices first, especially
1 and 5.

More detail: `docs/FILTERS.md`, `docs/SWP30_MEMORY.md`, `docs/S-MU2000_COMPARISON.md`, and README_STATUS.md
("Filter cutoff and headroom", "Portamento on mono parts", "Voice LFO", "Filter types of OS V1.20", "Filter saturation",
"Cutoff curve between octaves").
