# Fast LOAD and SAVE (native I/O routines)

The emulator is paced at 25 ns per instruction when sound is on. So a LOAD takes as long as the OS needs instructions for
it. Fast I/O replaces the OS's busiest load/save loops with C++ that does the same work in no emulated time. It is
**on by default**; `--no-fast-io` turns it off.

## The two candidates, measured

I measured both "bigger shortcuts" before building either. I made a PC histogram of a card LOAD of an ALL file with
samples (`--hist`, OS V1.22, `AUTOLD_1.R2A` + `.R3A`, 4 MB):

| Where the load's instructions went | Share |
|---|---|
| Card ready wait (RAM `0x8C1303D6`): one timer tick (about 0.1 ms) before each look at the ready line, twice per 512-byte page | 20.7 % |
| Sample upload loop (`0x8C185B34`–`0x8C185BB0`): about 24 instructions per 16-bit sample into IC57's wave port | 14.8 % |
| Page read loop (`0x8C130AE0`): about 5 instructions per byte from the card's data port | 7.2 % |
| SmartMedia ECC (`0x8C12F954`) | **0 %** |
| Kernel and the other tasks (service calls, the kernel's call trace) | about 30 % |
| Pattern / sample bookkeeping, FAT, the rest | the remainder |

Results for the two candidates:

* **Native ECC alone** does nothing for a LOAD. The OS does not check the ECC of file data it reads; ECC only runs
  on writes. On a SAVE, though, it takes almost half of what is left once the other loops are native. So it is
  included too.
* **Native copy and sample-upload loops** are where the time goes. They need the routines to be exactly
  equivalent; that is checked below.

The SCSI path was profiled the same way. A third of a SCSI LOAD was the driver's fixed waits (RAM `0x8C10120E`: 4 or
10 timer units, five per 2 KB cluster).

## What runs natively

| Routine (RAM, OS V1.22) | Native version |
|---|---|
| `0x8C1303D6` card ready wait (one tick) | Ends the card's busy time now and counts the tick off the time-out. Returns at once. |
| `0x8C130AE0` / `0x8C130B30` page read / write | Copies 512 + 16 (or 256 + 8) bytes between RAM and the data port. |
| `0x8C185BAE` sample upload loop | Writes the words to stream A / B (modes 0–3) with the same status reads and SWP30 counter reads. If a FIFO is full, it stops inside the OS's own wait loop. |
| `0x8C12F954` ECC of 256 bytes | The OS's arithmetic, with its parity table read from flash. It writes the same three bytes and the same stack contents. |
| `0x8C10120E` SCSI wait | No time passes. The SCSI controller completes whatever it would have completed during the wait. |
| `0x8C183B32` delay loop (busy-wait on SWP30 register 0x30F) | Counts the loop's iterations instead of running them and moves the clock to the head of the last one that would not have left, never past the end of the current `run()` slice. Unlike the rows above, emulated time still passes, instruction for instruction; only the polling is skipped. Bit-exact. |

### The sample-counter delay loop

This one is not a LOAD/SAVE loop. It runs all the time. The OS's delay routine (RAM `0x8C183B2A`, called with a
count of sample periods) re-reads SWP30 register 0x30F about 100 times per sample period until enough periods have
passed. In a 30 s run with all 16 channels playing, that was 15.4 million SWP30 reads (each one brings the chip up to
the CPU's time) and about 17 % of the instructions after boot.

The native version replays the loop arithmetically. An iteration reads the counter in its first instruction, and the
CPU advances its count before it executes an instruction, so the read at a loop head reached at count `h` sees
`(h + 1) x 25 ns`; the counter is `floor(ns / (1e9 / 44100))`, as `Swp30Port` computes it. An iteration is 9
instructions, or 11 on the path taken once the counter has wrapped past the value it started from. The native code
steps from head to head with those numbers until the iteration whose read would end the wait, stalls the CPU to that
head, and lets the loop's own code run from there: it reads the counter and returns at exactly the instruction the
loop alone would have. It never goes past `Sh3Cpu::run_end()`; the harness ends every `run()` at the next peripheral
event, so an interrupt is taken at the same instruction as without it (the loop then comes back here after the
handler). It only applies while 0x30F is the free-running counter (`Swp30Port::counter_free_running()`: a clock is set
and no recording runs). `step()` sets `run_end()` to the current count, so `--hist` and hooks see the original loop.

An earlier version stalled to the instruction at which the counter reached its end value. That is up to one
iteration earlier than the loop leaves, which moved everything after it by a few instructions: the same notes and
LCD, but not the same bytes.

Effect: bit-exact with the loop run in full on all four `tests/bitexact` workloads (interpreter and JIT: audio, LCD,
SDRAM, SRAM, MIDI OUT), with and without the SWP30 render thread. On the 16-channel MIDI workload (1.3 G
instructions) SWP30 reads 15.4 M -> 0.39 M and wall time drops about 5 % (Apple M1, interpreter: 11.98 s -> 11.43 s
with the render thread, 13.51 s -> 12.92 s without). `RS7000_NO_DELAY_SKIP=1` turns it off.

Each native routine:

* **Checks the code first.** Before every call it compares the code in RAM (and its literal pool) with V1.22's bytes. Other code, such as another OS version or a patched OS, runs as usual and is counted as "left to the OS".
* **Leaves the same state behind.** It makes the same device accesses in the same order and leaves the same registers, T bit and memory as the OS's code.
* **Takes no emulated time.** That is the point. The only intended differences are the two waits.

The CPU core runs them through `Sh3Cpu::add_native`. This is like a hook, but the JIT stays on: translated blocks end
before such an address and are never translated at it (`jit_tests`: "native routines inside a translated loop").

## Checks

* **`tools/fast_io_probe real.bin [--cases N]`** runs the OS's own code in the interpreter against the native routine
  for 200 random cases each. It compares all registers, the T bit, all 8 MB of RAM and the logged device accesses.
  * **Cases covered:** ECC, page read and page write (both page sizes), and the upload loop in all four modes.
  * **FIFO full:** every fifth upload case has the FIFO-full bits coming and going.
  * **Waits:** they are checked against what they must do.
  * **Result:** all identical, on Linux and in the Windows build under Wine.
* **Loads with and without `--no-fast-io`** give the same sample DRAM: all 64 MB have the same fingerprint (`--io-spans`). This held for a card and a SCSI load of AUTOLD_1, and for ALL-DATA (14 MB of samples) from both.
* **A card SAVE of ALL over the same files** wrote files byte-identical to the originals, with and without fast I/O.

One thing does change, and it is timing: how often the OS rewrites some card blocks during a SAVE depends on how
long the save takes. With all routines native, it erased and rewrote 26 more 16 KB blocks (5728 pages programmed
instead of 4896). With the ECC native but charged its old instruction time, the count was back to 4896. The files
were identical either way.

## Times (emulated seconds = real seconds with sound on)

| Operation | Before | Fast I/O |
|---|---|---|
| Card LOAD ALL, AUTOLD_1 (4 MB, 526 samples) | 7.74 s | 3.94 s |
| Card LOAD ALL, ALL-DATA (14 MB, few large samples) | 15.24 s | 1.52 s |
| SCSI LOAD ALL, AUTOLD_1 | 9.02 s | 5.60 s |
| SCSI LOAD ALL, ALL-DATA | 5.22 s | 3.70 s |
| Card SAVE ALL, AUTOLD_1 | 5.85 s | 1.57 s |
| Cold boot autoload of AUTOLD_1 from the card | 8.9 s | 4.6 s |

How much faster a load gets depends on the file:

* **Few large samples:** gain the most, because almost all their time was the copy and upload loops.
* **Many small samples:** keep a fixed per-sample cost in the OS's bookkeeping. For example, it scans an 8192-entry table per sample (`0x8C08DE70`).

What is left of a card load is mostly the kernel and the other tasks. Those run at a fixed rate per emulated second.
What is left of a SCSI load is mostly the loader waiting on the kernel between clusters.

## I/O turbo: no real-time pacing while loading or saving

The RS7000 plays nothing while it loads or saves. So during a load or save, a live run (sound, `--realtime`, or the
panel's sound) stops waiting for real time and runs as fast as the computer allows. This is on by default;
`--no-io-turbo` turns it off.

* **When it starts:** the harness watches the storage traffic: card pages, SCSI bytes and wave-memory words. 64 KB
  or more in one burst starts the turbo.
* **When it ends:** real time resumes 0.25 s of emulated time after the traffic stops. The pacer restarts from there,
  so there is no catch-up.
* **Sound meanwhile:** the sound device gets silence, kept at its latency target so it doesn't underrun. The browser
  panel gets nothing. The SWP30 keeps running inside the emulation, because the OS reads its counter during the upload.
* **Report:** a load or save of 1 s of emulated time or more prints, for example, `I/O turbo: a load / save ran
  unpaced, 4.1 s of emulated time in 0.8 s`.

On this (2-core) test machine, with `--audio null`:

| Load | Emulated | Wall clock |
|---|---|---|
| AUTOLD_1 from the card | 4.1 s | 0.8 s |
| AUTOLD_1 autoload at power-on | 4.4 s | 1.1 s |
| ALL-DATA (14 MB) from the card | 1.7 s | 1.1 s |

The sample memory came out the same. ALL-DATA gains less, because its emulated time is already short and the SWP30
and the card model take their share. To make device accesses cheaper, the bus now remembers which device owns a whole
4 KB page (`Sh3Bus::find`). Before that, it searched the region list on every access.

## Measuring

`--io-spans` prints each burst of card, SCSI and wave-memory traffic with its length in emulated seconds. It also prints the
sample-DRAM fingerprint at exit. For example, a scripted card LOAD of an ALL file:

```bash
rs7000_boot real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin --key 27@250M+3M \
  --card myfolder --key 25@1000M+8M --enc 1+@1030M --key 3B@1060M+8M --key 3B@1180M+8M --key 3A@1240M+8M \
  --io-spans --max 3000000000
```

The keys are LOAD, then file type ALL (encoder 2), then OK (F4), then LOAD! (F4), then YES (F3). The run prints
`fast I/O: ...` with how often each routine ran.

## Files

* `include/rs7000lcd/fast_io.hpp`, `src/fast_io.cpp`: the routines.
* `Sh3Cpu::add_native` in `include/rs7000lcd/sh3_cpu.hpp`, and the JIT side in `src/sh3_jit.cpp`.
* `NandChip::finish_busy`, `Spc::skip_ahead`.
* `tools/fast_io_probe.cpp`.
* `tools/ecc_probe.cpp` now uses the routines' real addresses. It called `0x13F92C`, the middle of the bit-packing helper, and failed on this dump. The ECC routine is at flash `0x13F954`, the compare at `0x13F9C8`, and the page check at `0x13FAB4`.
