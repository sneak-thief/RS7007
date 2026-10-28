# Knob sync: the knobs show the OS's values for the current track and knob mode

`include/rs7000lcd/knob_sync.hpp`, `src/knob_sync.cpp`, `tests/knob_sync_tests.cpp`.

The RS7000's knobs are plain potentiometers. The OS keeps its own copy of every knob parameter per track, and the
two mode buttons (SEQUENCE PLAY FX SELECT, AMP / FILTER / PITCH) give some knobs other parameters. On the real
unit, the knobs stop showing those values as soon as you change track or mode. The emulator's knobs can move, so
`KnobSync` reads the OS's values and draws each knob at its value. The same happens when a track's recorded
controllers move the value (for example a CC 74 sweep in the current track moves CUTOFF).

Only the knob as drawn moves. The emulated potentiometer and the OS's scan bytes stay where the knob was last turned,
as on the unit. When you turn the knob again, the page sends its new position from where it is drawn, and the OS
takes that as a turn.

An earlier version also moved the potentiometer and patched the scan bytes to hide the change. That raced the OS's
scan: now and then the OS caught the old and the new reading a few counts apart and took it for a turn. A turn makes
the OS stop playing that track's recorded controller until the next PLAY. In the owner's BLACK_RA pattern, with track
9 selected, its CC 74 sweep stopped one or two bars after PLAY.

* On by default whenever the panel page is served (`--panel-port`); `--no-knob-sync` turns it off,
  `--knob-sync` turns it on without a page (for tests), `--knob-log` prints each knob it moves.
* Checked every 1 M CPU instructions (25 ms of CPU time).
* A knob you have just turned (or `--pot`) is left alone for 12 M instructions, so the sync never fights a turn
  while the OS catches up.
  The hold is for that parameter only: if the track or the knob mode changes meanwhile, the knob shows the new
  parameter at once (a client may switch AMP/FILTER/PITCH right after a turn).
* The four MASTER EFFECT knobs are not synced. They are the same for every track, and their ranges depend on the
  selected master effect (with TEST3's effect, Master Effect 1 is an on/off value).

## How the OS keeps the values (all [I], read off the firmware and measured by sweeping each knob)

| What | Where |
|---|---|
| Current track | `0x8C527B0E` (0 = track 1) in pattern mode (`0x8C52652A` = 0), else `0x8C527B0C` (OS routine RAM `0x8C0D608C`) |
| SEQUENCE PLAY FX select | `0x8C507ED6`: 1 = BEAT STRETCH / CLOCK SHIFT / SWING, 2 = GATE TIME / MIDI DELAY / VELOCITY |
| AMP / FILTER / PITCH | `0x8C507ED9`: 1 = AMP, 2 = FILTER, 3 = PITCH |
| Track voice block | `0x8C520C00 + 0x52 x track` |
| Track sequence-FX block | `0x8C527300 + 0x5C x track` |
| Knob scan | raw `0x8C5046FA + slot`, samples `0x8C50472D` / `0x8C504745 + slot`, last reported `0x8C50475D + slot` |

The slot -> parameter map is the OS's routine at flash `0x36250` (a jump table on the slot that reads both mode
bytes). A knob is reported (and its parameter written) only when the samples are 4 or more counts away from the
last reported reading and give a different 7-bit value (flash `0x358D8`). A reported turn also stops the track's
recorded controller for that parameter until the next PLAY.

| Slot | Knob | Offset (voice block T / sequence block S) | Stored as (v = 7-bit knob value, reading / 2) |
|---|---|---|---|
| 0 | BEAT STRETCH / GATE TIME | S+06 / S+04 | 0..10 (v x 10 / 127) / % (v x 100 / 64, up to 200) |
| 8 | CLOCK SHIFT / MIDI DELAY | S+07 / S+10 | signed (v - 64) x 1.5, +-96 / v |
| 16 | SWING / VELOCITY | S+08 / S+05 | signed (v - 64) x 120 / 64 / signed (v - 64) x 2 |
| 1 | DRY <-> VARI | T+10 (vari), T+13 (dry) | first half: vari = 2v up to 127; second half: dry falls from 127 |
| 2 | TRACK VOLUME | T+03 | v |
| 9 / 17 | DELAY/CHO / REVERB | T+11 / T+12 | v |
| 10 | LFO SPEED | T+16 | v |
| 18 | LFO DEPTH | AMP T+1A, FILTER T+19, PITCH T+18 | v |
| 3 / 11 / 19 / 4 | EG ATTACK / DECAY / SUSTAIN / RELEASE | AMP T+3B..3E, FILTER T+3F..42, PITCH T+44..47 | v |
| 5 / 13 / 21 | CUTOFF / RESONANCE / FILTER ENV DEPTH | T+49 / T+4A / T+4D | v |
| 12 | PITCH BEND | T+38/39 | 14-bit word, v x 128 |
| 20 | PORTAMENTO TIME | T+34 | v |
| 6 / 14 / 22 / 7 | MASTER EFFECT 1..4 | `0x8C507F69 / 6B / 6D / 6F` | depends on the effect (not synced) |

Only pattern mode was checked; song-mode track numbers are not mapped.
