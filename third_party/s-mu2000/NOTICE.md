# Vendored: SWP30 core from S-MU2000

Origin: https://github.com/tarboh/S-MU2000 (`src/mame/sound/swp30.cpp`, `swp30.h`, `swp30_jit.cpp`),
fetched 2026-10-09 with curl from the repository the user named.
Re-checked 2026-10-15 against upstream commit 3d141eed (2026-10-15): `swp30.cpp` and `swp30.h` unchanged;
`swp30_jit.cpp` updated (upstream only added an iOS guard that turns the MEG JIT off on iOS).
Refreshed 2026-11-08 to upstream commit 21f09d2 (2026-11-05): the filter cutoff glides of dd74bfd and 21f09d2 (his
`doc/upstream.md` items 40 and 41) are ported into the patched core (README.md, "Filter glide").
Licence: BSD-3-Clause, see `LICENSE` (copyright tarboh; the code derives from MAME's `swp30`
by Olivier Galibert and other MAME contributors).

No ROM, firmware or sample data is included.

## Layout
* `orig/`  — the three files exactly as fetched.
* `src/mame/sound/` — the files the build uses. The full list of RS7000 changes (filter, voice EQ, LFO, pitch-EG
  readback, memory interface) is in `README.md`. The build-related differences from `orig/`:
  * `swp30.cpp`: the two `if(m_native) { ... }` blocks are wrapped in `#if SWP30_NATIVE_FX ... #endif`
    (value 0), because the MU2000-specific C++ effects layer (`dsp/fx_native.h` and friends) is not
    vendored. The chip's own MEG DSP (interpreter, or the x64/a64 JIT) runs the firmware's effect
    microcode instead.
  * `swp30.h`: two added methods, `set_sample_ram_at(base, word_base, bytes)` (the original hard-codes
    word address 0x1000000) and `set_sample_ram_view(base, word_base, words, keep)` (an overlay whose index is
    ANDed with `keep`, used to model the aliasing the firmware's RAM-size probe sees; our `compat/mamecompat.h`
    gained the matching optional `keep` argument of `set_overlay`).
  * `swp30.h` and our `compat/mamecompat.h`: `set_sample_ram_dirty_map(map)`, a byte per 16 KiB of sample RAM set on
    each write (the plug-in's project save).
  `diff -u orig/swp30.cpp src/mame/sound/swp30.cpp` (and `.h`) shows both.
* `../../src/state.h`, `src/compat/*`, `src/dsp/fx_native.h`, `src/compat_globals.cpp` — small
  stand-ins for the S-MU2000 support code the three files include (MAME device/memory shims,
  save-state macros, exec memory for the JIT, assemblers, debug globals). They are ours, not copies.
* `../../src/swp30_port.cpp` + `include/rs7000swp/swp30_port.hpp` — the RS7000 wrapper (bus device,
  44.1 kHz clocking, audio queue). Requires C++20; hidden behind a pimpl so the rest builds as before.

## Refreshing
Re-fetch the three files into `orig/`, copy to `src/mame/sound/`, re-apply the two `#if` wraps, and
rebuild; `swp_tests` must stay green. Set `SMU2000_MEG_JIT=0` to test the interpreter path.
