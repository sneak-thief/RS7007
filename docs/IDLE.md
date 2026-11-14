# The idle fast-forward

The RS7000's CPU is never idle. The OS's lowest-priority task does nothing but wake the sequencer task, so whenever
nothing else has work the two take turns through the kernel, thousands of times a second. On the unit that costs
nothing. In the emulator every one of those instructions has to be run, so it is most of what the emulated CPU does
while a pattern plays. The idle fast-forward skips those rounds when they cannot find anything new.

## What the OS does (traced, OS V1.22)

`cre_tsk` (TRAPA #31, r0 = −17) at boot shows fifteen tasks; the creation record has the entry at +8 and the priority
at +12 (lower runs first):

| Task | Entry | Priority | Role (from what it does) |
|---|---|---|---|
| 32 | `0x8C016488` | 1 | |
| 16 | `0x8C03D9A6` | 2 | |
| 9 | `0x8C13F1EC` | 3 | sound driver (waits on event flag 9) |
| 11 | `0x8C0E0268` | 4 | sequencer: one pass, then `tslp_tsk(1)` |
| 2, 3 | `0x8C03F368`, `0x8C0BB9C8` | 5 | |
| 4 | `0x8C05AAC8` | 6 | |
| 10 | `0x8C13F3A6` | 7 | |
| 6 | `0x8C032B20` | 8 | |
| 30, 31 | `0x8C0FC9CC`, `0x8C0F9212` | 9 | |
| 20, 12, 13 | | 10 | |
| 5 | `0x8C0E04EA` | 11 | idle: the loop below |

Task 5's loop (RAM `0x8C0E04F0`): `wup_tsk(11)` (TRAPA #31, r0 = −39, r4 = 11); then, if the byte at `0x8C527BE4` is
set, clear it and set bit 1 of event flag 2 (unless the byte at `0x8C52652A` is 3); and round again. Each sequencer
pass also sets event flag 9, so the sound driver runs a pass too.

Counted over 3 s of the AUTOLD pattern playing: 21,996 `wup_tsk(11)` from the idle loop, 22,888 sequencer passes and
as many flag-9 sets, against 1,499 one-tick sleeps of the timer-driven tasks (the kernel tick is 2 ms). A PC sample
every 1 ms found 62–78 % of the CPU's time in the kernel (`0x8C000000`–`0x8C010000`).

## The fast-forward

`FastIo::idle_wait` (`src/fast_io.cpp`) runs at the idle loop's head. The idle task runs only when every other task
waits, and what makes them ready again is an interrupt (the timers, MIDI, SCSI, the panel). So:

* if an interrupt has been taken since the loop head was last reached, one round runs as usual (the sequencer gets
  its pass, and anything it starts runs);
* otherwise, unless the display byte is set, the clock moves to the end of the current `run()` slice, which the
  harness ends at the next peripheral event, and the loop head is looked at again from there.

Every interrupt still gets its sequencer pass straight away. What is left out are the passes between interrupts that
find no new tick, no new MIDI and no new key. The code in RAM is compared with V1.22's before each use; anything else
runs as usual.

## Measured (AUTOLD playing, style changes, 31 s)

| | Instruction slots skipped | Wall time, JIT | Wall time, interpreter |
|---|---|---|---|
| Off | — | 3.38 s | 14.7 s (2.1× real time) |
| On | 52 % | 2.74 s | 7.9 s (3.9× real time) |

With the JIT the SWP30 is most of the remaining time, so the saving is smaller there; interpreted (the iPad) the
emulator runs nearly twice as fast.

**The music:** all 3,267 MIDI OUT messages are the same, in the same order. Measured from the MIDI clock before them,
the notes come at the same time (median difference 0, 90 % within ±0.05 ms, the largest 1.8 ms early during a style
change). The whole performance starts about 1.4 ms later, because the PLAY key was picked up on a later pass.

## Where it is on

* The plug-in: Setup's "Lower CPU use", on by default, saved with the project, switched at once.
* The iPad app: always on (it runs interpreted).
* `rs7000_boot`: `--idle-skip` (off by default, so its runs stay bit-identical to before).
