# SWP30 render thread

`src/swp30_port.cpp` / `include/rs7000swp/swp30_port.hpp`: the tone generator can run on a thread of its own, in
parallel with the SH-3. **Every sample, register value and frame is the same as with one thread** (the WAV, MIDI OUT
and the console log of a run are byte-identical in both modes and to the previous release).

| AUTOLD, 62.5 s of unit time, 2-vCPU VM, best of 4 alternating runs | wall time | x real time |
|---|---|---|
| one thread (`--swp-thread 0`) | 9.25 s | 6.76x |
| render thread (default) | 7.23-7.30 s | **8.56-8.64x** |

About 1.25x. The limit is the OS: while a song plays it reads voice status (register 0x04F) about 6 700 times per
second of unit time, and each read needs the chip brought up to that moment, so the CPU waits for the render thread
to finish the samples it has just asked for.

## Switches

* On by default in `rs7000_boot` on hosts with two or more cores. `--swp-thread 0` (or `RS7000_SWP_THREAD=0`) renders on
  the CPU's thread; `--swp-thread 1` forces it on.
* In the plug-in it is off unless chosen in Setup ("second processor core", 0.9.7; `Machine::set_swp_thread`).
* The `speed:` line says "SWP30 rendering N s on its own thread" in this mode.
* `Swp30Port::set_threaded(bool)`, `threaded()`, `sync()`. Off by default for other users of the class (tests, tools).

## How it stays identical

* Everything that changes the chip becomes a command, carried out in the order given: "render up to sample n"
  (from the sample-accurate catch-up on every register access and from the end of each CPU slice), register writes,
  wave-memory writes, the reset line, reset, the SMI geometry. Commands go through a lock-free ring (one producer:
  the CPU's thread).
* Whoever needs the chip's current state takes it (`Swp30Port::Hold`: an atomic flag taken by exchange) and first
  carries out everything still queued, itself if the render thread is idle: register reads, wave-memory reads, the
  key-on callback, `run_samples`, `dump_meg`, and every access to the SSI (IC57), whose recording and peak meters are
  fed by `on_frame` on the rendering side. So there is no hand-over when nothing is pending (the OS polls register
  0x10F about 900 000 times per second while it loads samples).
* `on_frame` / `on_sample` run on whichever thread is rendering, never two at once. Rendered frames reach the output
  queue in batches; `stats()` merges the rendering side's counters (call `sync()` first). The harness syncs once
  after the run before writing `--swp-wav`.
* The render thread spins about 100 us for work, then sleeps on a condition variable (a paced live run leaves it
  mostly asleep).

Tried and dropped: letting the render thread run ahead to the CPU's current instruction count (read from the other
thread). It needs every input stamped with its exact time, which moves the power-up reset release by a few samples
(audibly the same song, not byte-identical), and polling the counter slowed the SH-3 more than it saved. Smaller CPU
slices (to post "render up to now" more often) cost more in loop overhead than they gained.

## Tests

* `swp_tests` "render thread: identical output": three random sessions (key-ons, pitch / level / release writes,
  status reads, writes to the wave memory a voice is playing, reset pulses, SMI geometry changes, time in coarse and
  fine steps, the queue drained at random) on a threaded and an unthreaded port: every frame, every MELO sample and
  every read must match. A write applied out of order fails it.
* ThreadSanitizer: `swp_tests` and a full cold boot with sound (`--swp-thread 1`) report nothing.
* AUTOLD (with card load) and a paced `--realtime` run: identical WAV / MIDI in both modes; the Windows build (MinGW,
  under Wine) gives the same cold-boot WAV as Linux.

## Profiling the chip alone

`RS7000_SWP_RECORD=FILE rs7000_boot ...` (one thread only) records every input the chip gets with its sample number;
`swp30_replay FILE wave_words_lo_hi.bin [--wav OUT] [--repeat N]` replays it without the CPU and prints the render
speed and a hash of the output (byte-identical to the run's `--swp-wav`). AUTOLD renders at about 21x real time alone;
profile (perf): MEG effects JIT ~40 %, `awm2_step` 17 %, mixer 10 %, filters 8 %, 12-bit sample reads 6 %; about 8
voices sound per sample on average (11-12 while the song plays).
