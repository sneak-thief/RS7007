# MIDI and sample timing: profiling and jitter

`tools/timing_profile.py` runs a session and reports. `tools/timing_jitter.py` analyses a log. The log comes from
`rs7000_boot --timing-log FILE` (`include/rs7000lcd/timing_log.hpp`). The changes found by profiling are the SCIF clock
(`sh3_scif.hpp`, `onchip.hpp`), the MIDI OUT scheduler (`midi_scheduler.hpp`) and time-stamped Web MIDI on the page.
Tests: `midi_scheduler_tests` and `ui/tests/panel_test.py` ("timed MIDI").

[Don Solaris' RS7000 measurements](https://gearspace.com/threads/tight-sloppy-hardware-sampler-list.1025008/#post-11267550): **RMS jitter ~0.25 ms, max deviation ~2.7 ms**.

## Two layers

Timing can go wrong in two independent places, so they are measured separately.

1. **Emulated time: what the RS7000 itself does.** This covers when the OS puts each MIDI byte on the wire, when it
   keys a voice on the SWP30, and where the sequencer is. The emulator is deterministic in emulated time, so this
   layer shows the firmware's own timing on the emulated hardware. It is affected by the emulated hardware's accuracy:
   serial port timing, interrupt timing, and how fast the CPU is taken to be.
2. **Host time: what reaches you in a live run.** This covers when each MIDI byte reaches the computer's MIDI port, or
   the page, relative to its emulated time. The emulator runs in bursts, a chunk of instructions at a time, then waits
   for the audio device or the wall clock. So a byte sent the moment it is produced lands off its time by however
   far ahead the emulator was.

## The log (`--timing-log FILE`)

One line per event. `NS` is emulated time in ns (25 ns per instruction). `WALL` is the host's steady clock in ns.

| line | meaning |
|---|---|
| `midi,NS,PORT,B0[,B1[,B2]]` | a whole MIDI message on OUT A (0) / OUT B (1), at the end of its last stop bit; running status written out; real-time bytes on their own |
| `keyon,NS,MASK` | SWP30 key-on (hex voice mask): the internal sound starts |
| `pos,NS,TICK,BAR,SECTION,PATTERN,SONGMODE` | the sequencer every 250 k instructions (6.25 ms): song position (480 per quarter; -1 = stopped), bar in the pattern, section, pattern, song mode |
| `key,NS,CODE,DOWN` | a panel key (`--key`, the page, the window) |
| `deliver,NS,WALL,WHERE,PORT,N[,DUE,PUSHED]` | MIDI handed to the host port (`port`) or the page's WebSocket (`page`); scheduled bytes also have their due time and the time the emulator produced them |

## The analysis (`tools/timing_jitter.py LOG [--json OUT]`)

* **The grid.** A straight-line fit of the song position against time gives the tempo and each moment's tick. Each
  event's position in the section's loop is the OS's bar counter plus the ticks since that bar began.
* **Jitter** is measured per event. Events at the same position are the same musical event played again; for a
  chord, the k-th note each time. Jitter is how far each repeat lands from the median of its repeats. A constant
  latency, swing or a recorded, off-grid feel are the same every time, so they do not count; only variation does.
  Each stream is reported three ways: all of it, steady state, and within one bar after PLAY or a section switch.
* **MIDI clock (F8)**: each clock against the nearest 1/24 quarter, extra or missing clocks, and how many are more
  than 2 ms late.
* **Section switches**, one row each:
  * press to switch;
  * the first event after it;
  * for notes, key-ons and clock in the bar after it, how late they are on average and at most, against the same
    events when the pattern loops normally.
* **Positions with fewer or more events than usual** (missing or doubled notes), flagged when they are near a switch.
* **Live delivery**: host time minus emulated time, minus its median over the surrounding 2 s. A slowly moving latency
  is reported as drift, not jitter. For scheduled bytes, how late they were sent against their due time.

`tools/timing_profile.py BOOT FLASH --style-rom ... --wave-image ... --card DIR` boots cold and presses PLAY at 1500 M.
It then presses section keys `--switches` times, `--every-ms` apart. The default is 4370 ms, which is not a whole
number of 1/16 notes, so the presses land at every phase of the bar. Visits of 19370 ms let each section loop twice.
Options after `--` go to `rs7000_boot`, for example `-- --realtime --midi-out-a-port /dev/null` for a live run, or
`--no-scif-sync` / `--midi-immediate` to compare with the old behaviour.

## Measured (owner's AUTOLD, 140 BPM, 8-bar sections A-D)

### Emulated time

The 16-switch run, 4.37 s apart:

| stream | steady RMS / max | 1 bar after PLAY or a switch: RMS / max |
|---|---|---|
| MIDI OUT note-on | **0.16 / 1.32 ms** | 0.56 / 4.5 ms |
| SWP30 key-on (internal sound) | **0.18 / 1.37 ms** | 0.35 / 3.1 ms |
| MIDI clock F8 | 0.12 / 1.64 ms | 0.45 / 7.9 ms (one clock held up, see below) |

In steady state both kinds of note are inside the reference.

**Section switches.**

* **When the switch happens.** A section key takes effect on the next 1/16 note: press to switch was 10-118 ms,
  following the phase of the press. No notes went missing or doubled at any switch.
* **What the OS does at a switch.** At the switch the OS stops the song-position counter for about 6 ms while it sets
  up the new section, then catches up.
* **The flood of MIDI after a switch.** Over the following ~30 ms it sends a dense run of MIDI, back to back at
  31250 baud:
  * note-offs for every note still held;
  * the new section's controller settings (CC 11, 10, 74, 71, pitch bend ...);
  * the new notes.
* **What that does to the notes and the clock.**
  * The first notes on MIDI come out 3-6.5 ms after the switch's grid time.
  * Against the same notes when the pattern loops without a switch, notes are late by +0.0..+0.9 ms on average and
    +2.6..+5.3 ms at most. Key-ons are late by at most +0.6..+2.3 ms.
  * The OS does not put the F8 clock ahead of queued bytes, so on B -> C one clock waited 9.6 ms behind the
    controller dump.
* **Firmware or emulator?**
  * The MIDI part of this is the firmware working the 31250-baud port, which the emulator reproduces byte for byte.
  * The key-on part, and the 6 ms set-up, scale with the CPU's speed. The emulator takes 25 ns per instruction, a
    guess (README_STATUS, "Timing"). If the real SH7709S does nearer 1 instruction per clock at 80 MHz, the set-up
    takes half as long. The worst key-on lateness would then be about 1.2 ms and the MIDI notes' about 2.7 ms, which
    is the reference's max. Measuring the real unit's switch latency would settle the CPU speed.

### What changed in the emulated serial port

The SCIFs (MIDI OUT A / B) used to advance only at the end of each 10 000-instruction chunk, so the next byte could
start up to 250 µs off. They are now brought up to the CPU's clock before every register access, and the end of each
byte ends the chunk. MIDI bytes now start and finish on the instruction (`OnChip::scif_sync`; `--no-scif-sync` for the
old behaviour). On the 16-switch run, all MIDI note-ons went from RMS 0.45 ms (max 7.4) to 0.36 ms (max 4.5). The old
timestamps were also off: the port's clock dropped idle time, which is now fixed.

### Host time (live runs, the computer's MIDI port)

Measured in this 2-core cloud container, with `/dev/null` as the port:

| | RMS | p99 | max |
|---|---|---|---|
| before: each byte sent the moment the emulator produced it (`--midi-immediate`) | 3.16 ms | 9.4 ms | 38 ms |
| scheduled, paced by the wall clock (`--realtime`) | **0.30 ms** | 0.57 ms | 16 ms (a thread stall) |
| scheduled, paced by an audio device (`--audio null`) | **0.43 ms** | 1.08 ms | 11 ms |

The remaining rare peaks are the host not running the scheduler's thread on time, on a shared 2-core machine. On a
desktop with free cores they should be rarer. The audio-paced mapping also drifts by about 1 ms over a minute. That is
a slowly moving latency, not note-to-note jitter: consecutive bytes move by 0.04 ms RMS.

## The MIDI OUT scheduler (`include/rs7000lcd/midi_scheduler.hpp`)

In a live run (an audio device, `--realtime`, or the page's sound) every byte for a host MIDI port gets a due time:

    due = emulated time of its stop bit + offset (+ --midi-latency)

A thread of its own sends it then. It sleeps until 2 ms before the due time, then yields on the CPU. It asks for a
higher priority: SCHED_FIFO if allowed, time-critical on Windows. The offset (`EmuWallMap`) comes from:

* **With an audio device:** the moment the sound of that emulated time is heard. That is "now + the audio queue −
  how far the emulator is past it", filtered slowly, because the queue drains in device blocks. So MIDI lines up with
  the sound. `--midi-latency MS` adds to it (default 0).
* **With the wall-clock pacer:** the pacer's reference, which the emulation stays 20-25 ms ahead of, plus
  `--midi-latency` (default 5 ms).

If the emulator falls behind real time, the bytes are past due and go out at once. If the mapping jumps by more than
40 ms (a restart after a slip), it re-anchors. Bytes of one port never overtake each other. `--midi-immediate` turns
the scheduler off. Runs that are not live (no pacing) send at once as before, since nobody is listening in real time.

## The page (Web MIDI)

The emulator now sends `{"t":"midi","port":"A","b":[...],"m":[[N,E],...]}`:

* `b`: whole messages, with running status written out (Web MIDI rejects running status) and real-time bytes on
  their own.
* `m`: for each message, its length and the emulated time `E` (ms) it left the RS7000.

The page plays each message with a Web MIDI time stamp, `E + off + latency`:

* `off` maps emulated time to `performance.now()`. It is the smallest arrival-minus-`E` of the last 5 s, i.e. the
  least delayed arrival. It follows a smaller value at once and a larger one by at most 1 ms per second. A step of
  more than 100 ms (a restart) is taken at once.
* `latency` is 30 ms, or the page's own sound delay when its sound is on, so MIDI and sound line up.

The browser's MIDI stack then does the timing, so the WebSocket's and the emulator's bursts no longer reach the
synth. Messages without `m` (older emulators) are sent at once as before. `RS7000Panel.midiTiming()` shows `off` and
`latency`.

## Not done / open

* **The CPU's speed** (above): the one emulator parameter that changes switch latency. Comparing a measured switch on
  the unit with `timing_profile.py` would calibrate it.
* **The native window has no MIDI path of its own.** It uses the host ports, scheduled as above.
* **Audio onset.** A key-on is exact to the sample: the SWP30 port catches up before every register write. The audio
  path was not profiled further.
