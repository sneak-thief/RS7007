# MASTER EFFECT knobs and type: kept between sessions

The four MASTER EFFECT knobs and the effect type selector come back where they were left when the emulator, the page
or the panel window is started again, and the effect sounds as the knobs show.

* **The page** keeps all its knobs in `localStorage` (`rs7000.knobs`, as before) and now the effect type too
  (`rs7000.fx`). It starts with them drawn, and its `state` message on connect carries them. When the emulator answers
  with its own knob positions (`pots`), the page keeps its MASTER EFFECT knobs; the other knobs follow the emulator
  (knob sync).
* **The panel window** keeps `fx` and now `mfx1`..`mfx4` (raw 0..255, slots 6 / 14 / 22 / 7) in `rs7000_panel.ini`.
* **The emulator** (`MfxRestore`, `include/rs7000lcd/mfx_restore.hpp`) sets the effect type at once and then turns each
  knob to its saved position.

## Why the knobs have to be turned

Measured on the OS (V1.22) with `--pot` and `--key` from a cold boot; the effect parameters are at `0x8C507F69`,
`6B`, `6D`, `6F` (MASTER EFFECT 1..4):

| What | When | Result |
|---|---|---|
| Knob already at its position when the scan starts | before about 20 M instructions | taken as the starting point and **not applied**: the parameter keeps its default |
| Knob moved | from 20 M on | applied, as a turn |
| Effect type selector set at power-on | | honoured; the type's **defaults are loaded at 40..45 M**, overwriting any turn before that |
| Effect type changed later | | the new type's defaults are loaded, whatever the knobs show (as on the unit) |

MULTI COMP's defaults are `38 45 42 42`. With the knobs at 200 / 40 / 128 / 0, turning them from the command line gives
`53 14 40 01`.

So `MfxRestore` waits until 60 M instructions (and 6 M after the request, so the type in the same message is taken
first). It then moves each knob 32 counts off its target for 3 M instructions, and then onto it. Both moves count as
turns (4 or more counts and a new 7-bit value), so the parameter ends at the knob's value even when the potentiometer
already sat there. Knob 4 at 0 shows why this matters: the potentiometer starts at 0, so without the nudge the OS keeps
the default `42`.

* A request for a knob this run has already set (restored, or turned by the user), with the same value, is ignored. A
  page that reconnects to a running emulator therefore moves nothing.
* A user turn while a restore is pending wins.
* The emulator prints each move (`master effect knob restore: slot 6 -> 168 ...`).

Checked end to end, page and window: MULTI COMP with the knobs at 200 / 40 / 128 / 0 comes back as `53 14 40 01`, the
same as turning them (`ui/tests/native_panel_test.py`; `ui/tests/panel_test.py` checks the page side; `mfx_restore_tests`
checks the timing).

Not covered: the EFFECT ON/OFF state (a key the OS toggles). A pattern or style loaded at power-on may set its own
values afterwards; on the unit too, a load changes the parameters without moving the knobs.
