# RS7007: Emulation Build & Technical Details

This document tells you how to build and run the emulator - as well as how it was built.

## Build

You need a C++20 compiler and CMake. SDL2 (`libsdl2-dev`) is needed for the native panel window. Python 3 and
Playwright with Chromium are only needed for the UI tests.

```
git clone https://github.com/sneak-thief/RS7007 rs7007
cmake -S rs7007 -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build              # 21 test programs
```

* Windows: see [README_WINDOWS.md](README_WINDOWS.md) (MinGW-w64 cross-build from WSL, or MSYS2).
* iPad: see [README_IOS.md](README_IOS.md) (Xcode, from `ios/app`).
* Plug-in (Windows VST3 & CLAP; macOS VST3, AU & CLAP; Linux VST3 & CLAP): see [README_VST3.md](README_VST3.md) (JUCE; MinGW-w64 from WSL, Xcode, or GitHub Actions for all three).

## Runtime commands & options

Make a folder called SmartMedia and put your RS7000 files in it.
The panel in its own window, with sound, a card folder, and the SRAM kept in a file:

```
./build/rs7000_boot rs7000_program_merged.bin --cold --style-rom ic93_style.bin \
    --swp-wave-image wave_words_lo_hi.bin --panel-native --audio pulse \
    --card SmartMedia --card-mb 128 --card-writeback --sram-file sram.bin
```

On Windows use `--audio wasapi`, on macOS `--audio coreaudio`.

The ROM files, the audio output and the MIDI ports can also be chosen in the panel's menu (**Emulator setup**,
[README_NATIVE_PANEL.md](README_NATIVE_PANEL.md)); they are kept in `rs7007_setup.ini`, so the next start needs no paths.

The same with the browser panel: replace `--panel-native` with
`--panel-port 8765 --panel-html rs7007/ui/dist/rs7000_panel.html`, then open `http://127.0.0.1:8765/`.

* A live run (sound, panel or `--realtime`) runs until you close the window or press Ctrl-C. Both save SRAM, flash
  and card. `--max N` stops after N instructions (25 ns each).
* The boot takes about 8 s of unit time. Then press KEYBOARD and play the TRACK keys, or load a song or pattern from
  the card and press PLAY.
* The full option list is in the comment at the top of `tools/rs7000_boot.cpp`. The main groups are below.

### Sound

| Option | Description |
|---|---|
| `--audio pulse` / `pulse:SINK` | PulseAudio or PipeWire, loaded at run time (`libpulse0`). Also works in WSL2 through WSLg. |
| `--audio wasapi` / `wasapi:NAME` | Windows build: the default device, or the first whose name contains NAME. |
| `--audio coreaudio` / `coreaudio:NAME` | macOS build: the default device, or the first whose name contains NAME. |
| `--audio cmd:COMMAND` | Raw S16LE 44.1 kHz stereo into a command, e.g. `cmd:aplay -q -f S16_LE -r 44100 -c 2`. |
| `--audio null` | Real-time pacing without sound. |
| the panel page's SOUND button | Streams to the browser (Web Audio). |

* **Pacing:** with an audio device the run is paced by the device's clock. With only the browser listening, or with
  `--realtime`, it is paced by the wall clock.
* **Output controls:**
  * `--audio-latency MS` is the total queue (default 100 ms).
  * `--audio-outs 1-2,3-4` sends the mix to several channel pairs of a multi-channel device, e.g. an interface's
    line out (1-2) and headphones (3-4). The default is 1-2.
  * `--audio-also DEV` (repeatable) plays the same sound on another device too, e.g. when a driver shows an
    interface's line out and headphones as two separate stereo devices.
  * MASTER VOLUME scales the live outputs.
  * `--limiter` starts with the true-peak limiter on.
* **Recording:** `--swp-wav out.wav` records the chip's output (before MASTER VOLUME).
* **Level:** the outputs have the RS7000's analog headroom: 6 dB above a resampled sample's full scale, so a mix that
  clips when resampled stays clean on the outputs, as on the unit ([docs/OUTPUT_LEVEL.md](docs/OUTPUT_LEVEL.md); since 2026-11-02 the
  outputs are 6 dB quieter than before).
* **Sampling input:** `--audio-in SOURCE` feeds the SAMPLING INPUT (sample with SOURCE = A/D INPUT):
  `pulse[:SOURCE]` or `cmd:COMMAND` on Linux / WSL2, `wasapi[:NAME]` or `wasapi-loopback[:NAME]` (what an output
  plays) on Windows, `wav:FILE[,loop]` or `sine:HZ[,DB[,L|R]]` anywhere. `--audio-in-gain DB` is the INPUT knob,
  `--audio-in-monitor 0` stops it being heard on the record page, `--audio-in-through` feeds it in normal play too.
  TRIGGER LEVEL 64 means half of full scale. See [docs/AUDIO_INPUT.md](docs/AUDIO_INPUT.md).
* **The run's speed:** it prints `speed: ... x real time` at the end. On a 2-core machine a playing song runs at about
  8.5× real time (SH-3 JIT, SWP30B on its own thread; about 6.4× with `--swp-thread 0`). A live run needs only 1×, so
  this is headroom. If the host can't keep up, the run says "falling behind real time".

### MIDI

* **Your computer's MIDI ports:**
  * `--midi-list` lists them.
  * `--midi-in-port P`, `--midi-out-a-port P` and `--midi-out-b-port P` connect them, by number or part of the name.
  * Windows and Linux only. The macOS standalone can't open the computer's MIDI ports yet: use the browser panel's
    Web MIDI there, or the plug-in.
* **The browser's ports (Web MIDI):** use the MIDI box on the panel page.
* **MIDI CC Pickup** (soft takeover for incoming knob CCs): the panel button, or `--midi-pickup`.
* **Timing:**
  * `--midi-latency MS` adds delay to live MIDI OUT.
  * `--midi-immediate` sends each byte as soon as it is produced.
  * `--timing-log FILE` with `tools/timing_jitter.py` measures timing; see [docs/TIMING.md](docs/TIMING.md).
* **Files and scripts:** `--midi-in F` and `--midi-out-a F` / `--midi-out-b F` feed and capture raw bytes.
  `--midi HEX@INSN` sends bytes at a given instruction count.

### File storage

```
./build/smcard new myfolder card.smc --mb 64             # a card image from a folder (also: ls, check, export)
./build/scsidisk new myfolder disk.img --mb 500          # a FAT16 disk image (also: ls, info, export)
./build/rs7000_boot ... --card myfolder --card-writeback # card backed by a folder, changes written back
./build/rs7000_boot ... --card card.smc --card-save card.smc
./build/rs7000_boot ... --scsi 0=disk.img --scsi 3=cd.iso,cdrom
./build/rs7000_boot ... --sram-file sram.bin --flash-file flash_state.bin
```

* **The card**
  * Nothing on it is written back unless you give `--card-writeback`, `--card-export DIR` or `--card-save FILE`.
  * `--card-ro` sets write protect.
  * Details: [docs/SMARTMEDIA.md](docs/SMARTMEDIA.md).
* **SCSI**
  * Drives use IDs 0–5 and 7 (6 is the RS7000).
  * Writes go straight into the image file.
  * Details: [docs/SCSI.md](docs/SCSI.md).
* **SRAM and flash files**
  * `--sram-file` is the 128 KB battery SRAM. `--flash-file` is the 4 MB program flash; your `rs7000_program_merged.bin`
    is never modified.
  * Both are saved atomically every `--save-every N` instructions (default 20 M), at exit and on Ctrl-C.

### Other options

| Option | What it does |
|---|---|
| `--aieb2`, `--aieb2-wav F`, `--aieb2-monitor` | Installs the AIEB2 board, records its 8 outputs, mixes AS1-AS6 into the main output |
| `--key CODE@START[+HOLD]`, `--pot SLOT=V@START`, `--enc K+@START` | Scripted panel input (codes: [docs/RS7000_panel_map.md](docs/RS7000_panel_map.md)) |
| `--cold` | Boots the real flash dump from the reset vector, as the unit does ([docs/COLD_BOOT.md](docs/COLD_BOOT.md)) |
| `--style-rom F` | The style ROM (IC93; the schematic's alternative IC43 is untested, see README.md) |
| `--no-jit` | The SH-3 interpreter instead of the JIT |
| `--no-fast-io`, `--no-io-turbo` | Turn off the native LOAD/SAVE loops, or unpaced loading |
| `--console`, `--png F`, `--trace F` | The OS's debug console, the final LCD picture, an LCD bus trace |
| `--battery VOLTS` | The backup battery voltage (`--battery 0` shows the "Backup Battery Low" box) |
| `--key-dwell N` | Each key change from the browser panel or the window is shown to the OS for at least N reads of its key column (default 3; 0 = at once). The OS reads one key column a millisecond and needs a state on 3 reads, so quick taps are then never lost |
| `--swp-thread 0` | Render the SWP30B on the CPU's thread (default: its own thread on 2+ cores; same output either way, [docs/SWP30_THREAD.md](docs/SWP30_THREAD.md)) |

## How it was built

```
 SH-3 CPU (interpreter + x86-64/arm64 JIT) ── bus ─┬─ flash IC37/IC79, style ROM IC93, SDRAM, battery SRAM
 on-chip: INTC, TMU, WDT, RTC, ADC, ports,         ├─ SWP30B tone generator (S-MU2000 core, own thread) + IC57 port
          BSC, DMAC, SCI0 console, SCIF1/2 MIDI    ├─ SED1335 LCD controller → 240×64 panel
                                                   ├─ front panel: switch matrix, LEDs, pots, encoders, pads
                                                   ├─ SmartMedia NAND ↔ host folder / image
                                                   ├─ SCSI controller (IC51) ↔ image files
                                                   └─ AIEB2 I/O board (optional)
 host side: audio output + limiter, MIDI ports + scheduler, browser panel (WebSocket), native panel (SDL2)
```

| Path | What |
|---|---|
| `tools/rs7000_boot.cpp` | The emulator: wires everything together, the command line, pacing, live I/O |
| `include/rs7000lcd/sh3_cpu.hpp`, `src/sh3_cpu.cpp`, `src/sh3_sys.cpp`, `sh3_intc.*`, `sh3_jit.*` | SH-3 core: all opcodes, exceptions, interrupts, MMU/TLB; block JIT ([docs/SH3_JIT.md](docs/SH3_JIT.md)) |
| `.../sh3_bus.hpp`, `onchip.hpp`, `sh3_periph.*`, `sh3_sci.*`, `sh3_scif.*` | Physical bus and the SH7709S on-chip peripherals |
| `include/rs7000swp/swp30_port.hpp`, `ssi.hpp`, `aieb2.hpp` | SWP30B as a bus device, IC57 (wave-memory port, recording), the AIEB2 board |
| `third_party/s-mu2000/` | The vendored SWP30 core and its RS7000 changes ([third_party/s-mu2000/README.md](third_party/s-mu2000/README.md)) |
| `.../sed1335.hpp`, `virtual_lcd.hpp`, `rs7000_lcd*.hpp` | LCD controller, panel, bus adapter |
| `.../panel.hpp`, `panel_bridge.hpp`, `ws_server.hpp`, `native_panel.hpp`, `knob_sync.hpp` | Front panel hardware, browser bridge, native window, knob sync |
| `ui/` | The browser panel ([ui/README.md](ui/README.md); `python3 ui/build_ui.py` builds `ui/dist/rs7000_panel.html`) |
| `include/rs7000sm/`, `scsi.hpp`, `flash.hpp`, `fast_io.hpp` | SmartMedia stack, SCSI, flash, fast LOAD/SAVE |
| `.../audio_out.hpp`, `limiter.hpp`, `midi_ports.hpp`, `midi_scheduler.hpp`, `timing_log.hpp` | Host audio, MIDI and timing |
| `include/rs7000lcd/machine.hpp`, `src/machine.cpp` | The whole RS7000 as a library that a host drives block by block (the plug-in and the iPad app) |
| `plugin/` | The VST3 / AU / CLAP plug-in ([README_VST3.md](README_VST3.md)) |
| `ios/` | The iPad app ([README_IOS.md](README_IOS.md)) |
| `mame/` | A MAME driver for the RS7000 and SH7709S SCI/SCIF devices (not yet built in MAME; [mame/README.md](mame/README.md)) |
| `tests/`, `ui/tests/`, `scripts/` | Unit tests, browser and end-to-end tests, boot and card checks |
| `docs/` | Findings and design notes, one file per subject |

## RS7000 components

### SH-3 CPU

* **Instructions:** every SH-3 opcode. Decoding was checked against a disassembler over all 65 536 encodings.
  Delay slots, banked registers and privilege checks are included.
* **Exceptions:** real vectors (VBR + 0x100 / 0x400 / 0x600, reset at `0xA0000000`) and the SPC / SSR / EXPEVT /
  INTEVT / TEA updates.
* **Interrupts:** IRL, on-chip sources with the SH7709 event codes and IPRA–IPRE, NMI; SLEEP waits for one.
* **MMU:** a 4-way × 32-entry TLB. The cache's registers are stored, but the cache itself isn't simulated.
* **JIT:** `src/sh3_jit.cpp` is S-MU2000's SH-2 block JIT ported to the SH-3 (x86-64 and arm64). Its output is byte-identical to
  the interpreter's. `--no-jit` uses the interpreter.
  * Native code covers the kernel's interrupt entry and exit (`LDC`/`STC` of SR, SSR, SPC, VBR and the banked
    registers, `RTE`), software division (`DIV0S`, `DIV1`, `ROTCL`, `ROTCR`) and `BT/S` / `BF/S` with their delay slot.
    Only about 300 of the OS's instructions still go through the interpreter.
  * Checked by differential fuzzing against the interpreter (`jit_tests`, `JIT_FUZZ_PROGRAMS=N` for a soak).
  * `RS7000_PERF_MAP=1` (Linux) names each compiled block for `perf`; `RS7000_JIT_OFF=N` turns groups of the native
    forms off again, for bisecting.
* **Timing:** each instruction is taken as 25 ns, i.e. 2 cycles at 80 MHz. That is a guess, see [README_STATUS.md](README_STATUS.md).
* **Unverified:** some system details come from memory of the SH7709 manual and Linux's SH-3 code, not from hardware;
  [README_STATUS.md](README_STATUS.md) lists them.

### SWP30B tone generator

`rs7000swp::Swp30Port` is the chip at `0x14000000` (halfword registers). It wraps the SWP30 core from
[S-MU2000](https://github.com/tarboh/S-MU2000) (BSD-3-Clause; derived from MAME), with RS7000-specific fixes listed in
[third_party/s-mu2000/README.md](third_party/s-mu2000/README.md). This emulation is NOT YET COMPLETE. Some registers aren't known. The Usual Suspects (TUS) are working on emulating the EX5 and this project will vendor their SWP30B core for this emulator when it's ready.

* **Timing:** every register access first runs the chip up to the CPU's current time, so each write lands in its own
  sample. This was proven equal to running the CPU and the chip in lock-step (`swp_tests`).
* **Wave ROM:** `--swp-wave-image F` takes the 16 MB dump as the [ROM dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) writes it (32-bit words, big-endian).
  `--swp-wave-le` takes a little-endian image.
* **Sample RAM:** 64 MB of SIMMs by default (`--swp-simm MB`). The OS's own RAM-size probe sees the size you set
  ([docs/SWP30_MEMORY.md](docs/SWP30_MEMORY.md)).
* **IC57 (the "SSI"):** modelled as far as its wave-memory port (loading samples) and its recording path (sampling and
  resampling, from MELO 0/1). Its digital-audio router is not modelled ([docs/SSI_IC57.md](docs/SSI_IC57.md)).
* **Reset:** the chip is held in reset while CPU pin PE6 (SWP-RES) is high, as the boot loader drives it.
* **Render thread:** by default the chip renders on its own thread, in parallel with the CPU. Every input becomes a
  command carried out in order, and whatever needs the chip's state (a register read, the IC57 port) first brings it
  up to date, so the output is byte-identical to one thread. `--swp-thread 0` turns it off ([docs/SWP30_THREAD.md](docs/SWP30_THREAD.md)).
* **Benchmarking the chip alone:** `RS7000_SWP_RECORD=FILE` records every input the chip gets during a run;
  `swp30_replay FILE wave_words_lo_hi.bin` replays it without the CPU and prints the speed and a hash of the output.
* **Comparison:** [docs/S-MU2000_COMPARISON.md](docs/S-MU2000_COMPARISON.md) compares this driver with S-MU2000's and lists what was taken over.

### LCD

The OS drives a SED1335 controller (IC54) with a 240×64 panel at `0xB4080000`. The model covers:
* command and parameter handling, and 32 KB of display RAM;
* text and graphics layers, overlay modes, the cursor, flashing and frame timing.

What the OS sets up (decoded from the OS image):

```
SYSTEM SET  31 85 07 28 63 3F 28 00   ext. CG, 6x8 cells, 41 bytes/line, 64 lines  -> ~69.4 Hz
SCROLL      00 0A 40  00 00 40        text at 0x0A00, graphics at 0x0000
CGRAM ADR   00 F0                     character generator at VRAM 0x7000
OVLAY       01                        two layers, text over graphics, XOR
```

* **Tools:** `tools/lcd_replay` turns a recorded bus trace (`--trace`) back into a PNG, and `lcd_tests` checks the boot
  picture pixel for pixel.
* **Modelled from the datasheet and MAME, not from hardware:**
  * the busy flag (bit 6 only);
  * MREAD (no dummy read);
  * the cursor shape and flash rates;
  * the 246 → 240 px clip.
* **Not modelled:** internal CG ROM mode and dual-panel timing.

### Front panel

`Panel` is the panel as the firmware sees it:
* the 11 × 8 switch matrix (SW-S / SW-IN);
* the LED strobes (LED-S / LED-D);
* 24 pots read through the multiplexer and the ADC;
* the encoders on PTF and the pads on PTH;
* the effect selector and card detect.

`panel_probe` runs the OS's own scan routines against it. The browser panel (`ui/`) and the native window draw the same
artwork, and share one keyboard map ([docs/PANEL_KEYS.md](docs/PANEL_KEYS.md)).

### MIDI ports

* **SCIF1** at `0xA4000140`: MIDI IN and OUT A.
* **SCIF2** at `0xA4000150`: OUT B.
* **The model:** 16-byte FIFOs, triggers, 31250-baud byte timing from the OS's own settings, and the status flags as
  latches.
* **Interrupts** go to the INTC.
* **Timing:** each port catches up to the CPU's time on every register access, so bytes start and end on the
  instruction (`--no-scif-sync` turns this off).
* **In MAME:** the same model exists as `sh7709s_scif_device` (`mame/`).

### SmartMedia and SCSI

**The SmartMedia card**, in layers:
1. a NAND chip on the CPU bus (data port, control latch, port C status lines);
2. SSFDC block mapping and ECC;
3. FAT12/16;
4. import from and export to a host folder.

**The SCSI controller** (IC51, a Fujitsu MB8660x-family SPC) drives image-backed disks and CD-ROMs, using PIO and DMA.

The register details, and what has been checked, are in [docs/SMARTMEDIA.md](docs/SMARTMEDIA.md) and [docs/SCSI.md](docs/SCSI.md).

## Tests

* **`ctest --test-dir build`:** 21 programs, about 11 000 checks, with no test framework:
  * CPU, JIT, bus and peripherals;
  * SWP30 (including the render thread against one thread), audio and limiter;
  * SCIF, SCI, SPC and SCSI;
  * SmartMedia, flash and panel;
  * knob sync, piano roll, MIDI, timing.
* **`ui/tests/`:**
  * `panel_test.py`: the page in headless Chromium;
  * `e2e_emulator.py`, `piano_roll_test.py`, `native_panel_test.py` and `native_piano_roll_test.py`: the real emulator with the page or the window.
    These need your dumps.
* **`scripts/cold_boot_check.sh` and `scripts/card_check.sh`:** boot and card regression checks.
