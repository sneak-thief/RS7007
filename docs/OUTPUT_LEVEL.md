# Output level and headroom

Measured 2026-11-02 with the test pattern CLIPTEST (16 bars on TriSineA, filter bypassed: volume stairs, 1 to 8
voices, velocity steps, a 4-voice chord at full level), played on the owner's RS7000 and recorded twice: by
resampling inside the unit, and from the analog outputs into an audio interface at a fixed gain. Then MULTI COMP on,
threshold offset -10, 0 and +10 (the other offsets 0), both ways again. Levels below are on the resampling scale
(0 dB = 16-bit full scale of a resampled sample); the analog takes are moved there by one fixed offset (+11.6 dB),
found on the quiet steps and the same for all seven analog takes.

## Resampling and the analog outputs carry the same signal, with 6 dB between their limits

* Below 0 dB the two agree within 0.1 dB at every step of every take.
* **Resampling** flat-tops at 0 dB: from 6 voices on, and the whole 4-voice chord (3341 samples pressed flat in
  bars 13-15). With MULTI COMP at threshold +10 the chord is 3 % distortion.
* **The analog outputs** stay clean above it: the chord reaches +3.0 dB with no effect, +5.0 dB with MULTI COMP at
  +10, with no flat tops. The SWP30B's DAC range is +6.02 dB on this scale (18 bits, DAC >> 1 = resampling).

## The emulator, before and after

* **Resampling** was already right (calibrated 2026-10-18 against the owner's resamplings, `docs/FILTERS.md` "Level"):
  the emulator's CLIPTEST matches the unit's resampled one within 0.5 dB, with the same 3341 flattened samples.
* **The outputs** (speakers, the browser's sound, `--swp-wav`, the iPad app) used the same scale, so they clipped
  6 dB before the unit's analog outputs: chords at full level, and MULTI COMP's make-up gain. Turning MASTER VOLUME
  down did not help (the clipping came before it).
* **Since 2026-11-02** the outputs take DAC >> 2: 6 dB lower than before, and only the chip's own DAC limit clips them,
  as on the unit. `Swp30Port::on_frame` sees the frame on the resampling scale, unclamped (what IC57 passes through
  and the AIEB2 monitor add is on that scale too); the queue gets half of it. Resampling (IC57 recording MELO 0/1 >> 5)
  is unchanged. CLIPTEST through the emulator's outputs now matches the unit's analog take within 1 dB at every step
  (the chord: -3.0 dBFS, clean). `swp_tests` "output headroom".
* Everything played or saved with `--swp-wav` is 6 dB quieter than before 2026-11-02 (turn the speakers up by 6 dB for
  the old loudness). The bit-exactness hashes of the audio change accordingly.

## MULTI COMP: did not match at first (fixed 2026-11-03)

The same takes through the emulator (MULTI COMP selected, EFFECT on, THRESH OFST knob at -10 / 0 / +10, which the LCD
confirms), on the resampling scale against the unit's analog takes:

| | Quiet steps | Volume stairs at CC7 127 | 4-voice chord |
|---|---|---|---|
| threshold -10, unit | -21.0 (CC7 48) | -13.2 | -6.2 |
| threshold -10, emulator | -18.2 | -5.6 | +0.8 |
| threshold 0, unit | -21.0 | -7.8 | +0.6 |
| threshold 0, emulator | -18.2 | -4.9 | +6.0 (the DAC limit) |
| threshold +10, unit | -21.0 | -7.8 | +4.9 |
| threshold +10, emulator | -18.2 | -4.9 | +6.0 (the DAC limit) |

* **3 dB too much make-up gain:** on quiet material the unit's MULTI COMP adds 5.1 dB, the emulator's 8.0 dB, at every
  threshold.
* **The threshold hardly acts:** the unit at -10 holds the stairs at about -13 dB and the chord at -6 dB; the emulator
  lets them through almost as at 0 and +10. So the emulator's chord at 0 and +10 runs into the DAC limit, where the
  unit's stays at +0.6 and +4.9 dB.
* **What the OS changes:** turning THRESH OFST rewrites three constants of the effects DSP's (MEG) program, the same
  value in each: program steps `0F0`, `0FE` (scaled) and `105`; `0xE4` at -10, `0x47` at 0, `0x16` at +10
  (`--swp-dump-meg`). They scale each band's envelope into the index of a gain curve.
* **Fixed 2026-11-03** (`docs/MULTI_COMP.md`): two causes. The emulator's LOW / MID / HIGH OFFSET knobs were not at
  0 (+5 / +2 / +2 dB of make-up against the unit's 0 / 0 / 0), and the MID band's envelope read the HIGH band's
  attack/release sign, so a tone in the MID band (CLIPTEST's C3) was hardly compressed. The SWP30 core now gives the
  multiplier's conditional source the latched sign three steps late (RS7000 patch 14). With the knobs at 0 the
  table above becomes 0.21 / 0.18 / 0.56 dB rms at -10 / 0 / +10.
