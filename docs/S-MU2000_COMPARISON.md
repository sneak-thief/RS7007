# What S-MU2000 does for speed and timing, and what the RS7000 emulator does

Compared on 2026-10-15 against https://github.com/tarboh/S-MU2000 at commit `3d141eed` (2026-10-15): `src/mu2000.cpp`
(`run_cycles`, the per-sample loop, `build_bus`), `src/mame/cpu/sh2_jit.cpp`, `src/mame/sound/swp30*.{cpp,h}`,
`doc/design.md`, `doc/benchmarks.md`, `doc/upstream.md` (item 36). S-MU2000 runs a MU2000: an SH7043 (SH-2, 28 MHz)
and two SWP30s in real time. The RS7000 has an SH7709S (SH-3) and one SWP30B.

Measurements below: 460 M instructions of the cold boot plus a key press (11.5 s of unit time) on this project's
2-vCPU cloud VM; wall times on that VM vary by about +-10 % between runs.

| # | S-MU2000 | RS7000 emulator | Status / effect here |
|---|---|---|---|
| 1 | **SH-2 JIT** (`sh2_jit.cpp`): blocks of program-ROM code up to a branch are translated to x86-64 / arm64 / x86-32; common instructions emitted directly, the rest call the interpreter's `execute_one`; delay slots always interpreted; ROM and work RAM accessed directly, everything else through the bus; blocks never invalidated (ROM does not change); code in RAM is interpreted. Their benchmark: 1.7x over the interpreter (M1, arm64), 1.9x on x86-64 | Block JIT (`src/sh3_jit.cpp`, ported 2026-10-15) | **Ported** (`docs/SH3_JIT.md`): same structure and the same assembler; added for the SH-3/this emulator: code pages in SDRAM write-watched and invalidated, native delay slots, exact instruction clock, exceptions kept out of generated code, block chaining. Cold boot 1.34x -> 6.26x real time (interpreter of this release / JIT), byte-identical output. |
| 2 | Flat arrays for ROM/RAM (`mem_bus` `fast()` ranges) instead of MAME's `address_space` | Bus region list scanned per access (0.58x real time) | **Done (2026-10-15):** page table for plain RAM/ROM pages + instruction-fetch page cache + interrupt-poll cache -> 1.2-1.3x, byte-identical output. |
| 3 | Event-driven time slices (`run_cycles`): the CPU runs to the next peripheral event; a peripheral that schedules something new calls `abort_timeslice()` | 10 000-instruction slices, cut short at the next on-chip event (`onchip.next_event`) | Same idea, already there. |
| 4 | **MEG JIT** (`swp30_jit.cpp`): the effects DSP microcode compiled to machine code | Same file, vendored | Already on. Measured here: SWP30 rendering 0.32 s with the JIT, 2.57 s with `SMU2000_MEG_JIT=0` (8x); whole run 1.22x vs 0.98x real time. Updated to upstream's current `swp30_jit.cpp` (only an iOS guard changed). |
| 5 | MEG skip: quiet effect sections are not run (`SMU2000_MEG_SKIP`, on by default) | Same core | Already on (identical `swp30.cpp`). |
| 6 | **Lock-step timing**: each sample period the SH-2 runs that sample's cycles, then each SWP30 renders one sample, so every register write lands in the sample it was made in | The chip rendered after each CPU slice (~11 samples), so all writes of a slice landed before that slice's samples, up to 250 us early | **Done:** `Swp30Port` now runs the chip up to the CPU's current time before every register read or write ("sync on access"). `swp_tests` proves it bit-identical to a lock-step reference driven by 250 us slices; in the real boot the key-press sound now starts 10 samples later than before (its true time). Costs about 1 % (within noise). `--swp-batch` restores the old behaviour. |
| 7 | **SWP30 write wait**: 440 CPU cycles (15.7 us) per write to the master chip, except control slots 0x0E/0x0F outside the data channels 0x11/0x12/0x26; measured on a real MU2000 (layer onsets within 0.3 samples of the unit) | None (writes are free) | **Added as an option, off by default:** `--swp-write-wait NS` / `--swp-write-wait-mu2000` (15 714 ns), same rule, charged to the CPU with `Sh3Cpu::stall()`. In the cold boot it adds 112 ms of waits and moves the key sound 104 samples (2.4 ms) later, with the sound unchanged otherwise. Whether the RS7000's SWP30B holds the bus like this is unmeasured: compare a two-layer voice's onset on the real unit before turning it on by default. |
| 8 | Second SWP30 on its own thread, handed one sample at a time with spinning atomics | n/a | The RS7000 has one SWP30B. Rendering it on another thread would conflict with #6 (the CPU needs the chip's state at the time of each access) for a 3 % share of the time. Not done. |
| 9 | Audio-callback clock: the host asks for N samples, the emulator runs exactly that much (no clock of its own, so no drift) | Was free-running; now paced by the audio device (ring buffer + wait on queue level) or the wall clock | Equivalent result (no drift: the device consumes at its own rate and the emulator follows it). Done with the live-audio work. |
| 10 | Integer sample grid | Floating-point accumulator, reset with the chip | **Done:** samples are due at floor(t x 44100 / 1e9); a chip reset no longer restarts the grid. 11.5 s now gives exactly 507 150 samples (was 507 149); the batch-mode render differs from before in 39 frames by +-1 LSB. |
| 11 | Native XG engine (a C++ re-implementation of the firmware's sound driver) | n/a | Specific to the MU2000; the RS7000 runs its own OS. |

## What changed in the SWP30B driver (`Swp30Port`)
* `advance_to_ns(t)` (absolute time) and the integer sample grid; `advance_ns(d)` is now `advance_to_ns(now + d)`.
* Sync on access (default on when a clock is set): `set_sync_on_access()`, `stats().catchups`.
* Optional write wait states: `set_write_wait_ns()`, `on_write_wait`, `write_waits(idx)`, `stats().wait_ns`;
  `Sh3Cpu::stall(n)` adds n instruction slots of time.
* `on_sample` hook (called after every rendered sample) for tests and scopes; `stats().render_s` (host time spent
  rendering, shown in the harness's `speed:` line).
* Tests: `sample-accurate register timing` (lock-step equivalence), `write wait states`, `time grid`.

## Next steps, in order of gain
1. Measure #7 on the unit (two-layer voice, both layers panned hard, onset difference on a recording).
2. SH-3 JIT: an arm64 back end (S-MU2000's `a64asm.h`) for Apple Silicon hosts; register caching within blocks.
