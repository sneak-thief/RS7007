# RS7007 (Yamaha RS7000 emulation): status and to-do

This is my personal preservation project, an emulation of the RS7000 that runs the RS7000 firmware. 

I dumped the three program ROMs: IC37 + IC79 flash, IC93 style ROM: OS 1.22, kernel 1.10, data 1.22; the OS part of the dump is byte-for-byte the V1.22 firmware update). 

Nothing here contains Yamaha code. Want to use it? [Dump it yourself.](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper)

How to build and use it: [README_TECHNICAL.md](README_TECHNICAL.md). Subject-by-subject findings: `docs/`. This file is the state of each part, what is guessed, and the to-do list (with a dated log of what was done under each heading).

## Where it stands

From my personal perspective as a long-time user, the functionality is 100% and the sound is 99%. There are still some unknown registers in the vendored SWP30B tone generator DSP. Open an issue if you hear something amiss! 

**The real firmware runs and the unit is playable.** With your dumps, the boot loader, the HI7700 kernel (1.10)
and the OS (1.22) cold-boot to the main screen. From there:
* **Sound:** patterns and styles play through the SWP30B with filters, LFO,
  voice EQ and the output level calibrated against recordings of my unit.
* **Panel:** the standalone version has a panel works in a browser or a native window.
* **MIDI:** IN / OUT A / OUT B reach the host's MIDI ports or Web MIDI, with steady timing.
* **Storage:**
  * LOAD and SAVE work on SmartMedia (folder- or image-backed) and SCSI images;
  * battery SRAM and flash persist between sessions.
* **Sampling and resampling** work.
* **The AIEB2 board** works.
* **Plug-in (README_VST3.md):** the machine as a JUCE instrument with the panel in its window, version 0.9.1: VST3 and
  CLAP on Windows and Linux; VST3, AU and CLAP on macOS. It saves the whole machine with the project, has the Piano
  Roll, an SRAM file, I/O turbo and a CPU speed option. The Windows VST3 runs in the owner's Cubase and Maschine 3
  (0.9.0); the macOS AU and VST3 are tested as working on a Mac (2026-11-14). The Linux plug-ins are checked with test
  hosts only, the Windows CLAP with a minimal host under Wine, and the macOS CLAP not yet.
* **ROM dumping:** [Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) reads every ROM over the serial console (verified on
  an RS7000).
* **Speed:** about 8.5× real time while a song plays on a 2-core machine (SH-3 JIT, SWP30 on its own thread; 6.4× on one thread).

The main open items are listed under "To-do" below:
* waiting for a more accurate SWP30B emulation from The Usual Suspects' (TUS) EX5 emulation project;
* the LFO rate-register conflict with S-MU2000 (`third_party/s-mu2000/README.md`) but this will be solved by the above;
* a real MAME build.

[docs/COLD_BOOT.md](docs/COLD_BOOT.md) describes the boot, and [scripts/cold_boot_check.sh](scripts/cold_boot_check.sh) is its regression check.

```
 SH-3 CPU + JIT ── bus ──┬── flash (IC37/IC79) / style ROM (IC93) / SDRAM / battery SRAM   (done; flash writes persist)
 (complete)              ├── SED1335 LCD + 240x64 panel         (done, tested)
                         ├── SmartMedia NAND <-> host folder    (done; LOAD / SAVE work)
                         ├── SCSI controller + image drives     (done; LOAD / SAVE work)
                         ├── SWP30B tone generator + IC57 port  (plays; calibrated against the unit; IC57 audio router open)
                         ├── MIDI: SCIF1/SCIF2                  (done; host ports and Web MIDI, scheduled output)
                         ├── on-chip: INTC, TMU, WDT, RTC, ADC, ports, BSC, DMAC, SCI0   (modelled; some behaviour [I])
                         ├── front panel: keys, LEDs, pots, encoders, pads, card detect  (done; browser and native window)
                         └── AIEB2 I/O board (optional)         (outputs done; inputs open)
```

| Area | State | Evidence |
|---|---|---|
| SED1335 LCD controller + 240×64 virtual panel | **Done.** Text, graphics, overlay modes, cursor, flashing, timing; PNG/PBM output | `lcd_tests` 355 checks; boot picture is pixel-identical to a replay of the recorded bus traffic |
| SH-3 bus (`Sh3Bus`) | **Done.** P0-P3/P4 handling, big-endian RAM/ROM, 8/16-bit area width splitting, mirrors, stats | `bus_tests` 90 checks |
| SH-3 CPU | **Done** for the integer core: every SH-3 opcode (decode checked over all 65,536 encodings), delay slots, banks, privilege, exceptions with real vectors, interrupts (IRL, on-chip sources, NMI, SLEEP wake), MMU/TLB, cache registers | `cpu_tests` 168 checks, `jit_tests` 200; billions of instructions of the real OS raise no spurious faults |
| Boot harness (`rs7000_boot`) | **Cold boot of the real dumps works** (`--cold --style-rom`): reset vector → loader → kernel → OS → main screen, then normal use (live audio, panel, MIDI, storage). With only the V1.22 update file (no kernel) it still runs to `init EMIDOS` | console log, `scripts/cold_boot_check.sh`, `data/rs7000_boot.trace` |
| SCSI controller (CS5 + `0xC0000`) + drives | **Done** (`Spc`, `ScsiDisk`): selection, IDENTIFY, PIO and DMA data phases (DMAC channel 0 through the data port at CS5 + `0x1C0000`), status/message, the bus-free interrupt; hard disk / removable / CD-ROM drives on image files (`--scsi ID=IMAGE`), `scsidisk` image tool. The OS mounts FAT16 images, saves and loads ALL data, mounts ISO 9660 CD-ROMs. Register meanings inferred from the driver [I] | `scsi_tests` 2445 checks; cold boot with images (docs/SCSI.md) |
| SmartMedia card ↔ host folder | **Done.** NAND chip on the bus, SSFDC mapping and ECC, FAT12/16, folder import/export, `smcard` CLI, `--card` in the harness. The OS mounts the card; LOAD and SAVE of ALL files work (saved files byte-identical) | `sm_tests` 2473 checks; folder → card → export round trip is byte-identical |
| MAME driver (`mame/`) | **Written** (`ymrs7000.cpp`; SWP-RES polarity updated to the real boot, nothing else from the real dumps yet: kernel/ROM layout still to do): CPU 80 MHz, ROM/SDRAM/SRAM maps, SWP30 with 64 MB sample RAM and SWP-RES on PE6, SED1330 LCD, SmartMedia slot, GPIO, logged latches. Syntax-checked against MAME master (no errors/warnings from the driver); **not linked or run**, no ROM dumps. MIDI wired to a new SCIF device in the SH7709S core (`0002-...patch`); **compile-checked only** | `g++ -fsyntax-only` |
| On-chip peripherals (TMU, ADC, ports, BSC, DMAC, RTC, WDT) | **Modelled** (`sh3_periph.*`, `OnChip` delegates to it): TMU down-counters with prescalers, reload, UNF and TUNI lines; WDT (key protocol, interval/watchdog); RTC (BCD calendar with leap years, alarm, carry and periodic interrupts, START/RESET/ADJ, driven by the emulated clock); ADC single and scan conversions with real timing, ADF/ADST/ADIE; ports with direction bits and pin sources; BSC registers with the key-protected refresh timer (RCMI/ROVI) and SDMR writes; DMAC auto-request and `request()`-paced transfers through the bus; plain storage for CPG, UBC, CMT, DAC, UDI. Interrupt lines are reported, and delivered only with `--periph-irq`. **Register addresses are from MAME's SH-3 map and the OS's own accesses; register behaviour is from memory of the SH7709 family (no manual in the project) and the guesses are marked [I] in `sh3_periph.hpp`.** | `periph_tests` 128 checks; `panel_probe` runs the OS's own TMU delay and ADC scan against it |
| Console serial port SCI0 (`0xFFFFFE80`) | **Model done, ported to MAME.** `Sci` (`sh3_sci.{hpp,cpp}`): TDRE/RDRF/ORER/FER/PER latches (read 1, write 0 to clear), TEND, byte-accurate frame timing from SCBRR/CKS (SCBRR 15 = Pphi/512, 39 062 baud at 20 MHz), TE/RE gating, overrun, ERI/RXI/TXI/TEI levels; from the owner's SCI0 register model (`docs/SCI0_register_model.md`, `tools/sci0_model.py`), checked against the console driver replica. Boot harness console text now comes out of the model (output unchanged). Interrupts (ERI/RXI/TXI/TEI) are wired to the INTC in the harness; the kernel's console driver runs on them | `sci_tests` 91 checks; MAME device 62 checks (`mame/scif_test`) |
| Kernel / RTOS | **Real kernel runs** (HI7700, v1.10, from the owner's IC37 dump). Only the update-file path (no `--cold`) still answers `TRAPA #31` with "success" | cold boot |
| SWP30B tone generator, audio out | **Plays.** S-MU2000's `swp30` core (AWM2 voices, mixer, MEG effects DSP with JIT) as a bus device at `0x14000000`, sample-accurate register timing, live output and WAV (`--swp-wav`). RS7000 fixes to the core (filter cutoff curve, filter types of OS V1.20, saturation, voice EQ, LFO rate and LFO → filter, pitch-EG readback) are calibrated against the owner's recordings; the output level matches the unit within 0.1 dB. List: `third_party/s-mu2000/README.md` | `swp_tests` 4266 checks (registers, timing, synthetic voice through AWM2 → mixer → MELO, wave ROM interleave, bus window), also under ASan/UBSan and with JIT off |
| Front panel hardware (switch matrix, LEDs, knobs, encoders, pads, card detect) | **Done as a device (`Panel`, `panel.{hpp,cpp}`).** SW-S `0x14180000` / SW-IN `0x18100000` (switch matrix, wired-OR when several columns are strobed), LED-S `0x14100000` / LED-D `0x14140000` (the refresh routine's ten phases are decoded into the firmware's LED words, groups 0..9; the EFFECT LED is PTC5), analog: 24 slots behind the PTC7:6 mux bank and the ADC (ADDRAH..DH, AN0..3 / AN4..7 by ADCSR CH2), encoders on PTF (A is a latched pulse, B the direction level, PE0 falling edge clears the latches), pads PTH3/PTH4 (high = struck), EFFECT switch PTD0 (high = pressed), card detect PTC0 (low = card in; `--card-detect-high` flips it). **In the cold boot** the scan task runs (5,466 key scans, 5,472 LED commits, 132 k ADC reads in 300 M instructions); `--key 27@250M+3M` presses EDIT/ENTER and the OS reacts (closes the "Backup Battery Low" dialog; scans stay at ~9,750 per 400 M instructions). The encoder / pad interrupt line numbers are still unknown (the kernel's handler table can now be read from the dump); `Panel::on_irq` reports the event but nothing delivers an interrupt yet | `panel_tests` 207 checks; `panel_probe` runs the OS's own LED refresh, switch scan (all 88 codes), analog scan (banks 0..2), encoder handler and pad reader on the SH-3 core against the device (needs flash.bin) |
| MIDI | **Done, ported to MAME.** MIDI IN = SCIF1 RXD1, OUT A = SCIF1 TXD1, OUT B = SCIF2 TXD2 (per the owner). `Scif`: 16-byte FIFOs, triggers, byte-accurate 31250-baud timing synced to the CPU on every access, TDFE/TEND/RDF/DR as latches cleared by read-then-write-0, DR time-out, loop-back; interrupts wired to the INTC (SCIFA/SCIFB lines [I]). Host side: the computer's MIDI ports (`--midi-*-port`, scheduled OUT), Web MIDI on the page (time-stamped), raw files (`--midi-in`, `--midi-out-a/-b`). Steady-state note timing matches the owner's measurement of the unit (`docs/TIMING.md`) | `scif_tests` 81, `midi_ports_tests`, `midi_scheduler_tests`, `midi_pickup_tests` |
| USB / other serial | Not started | |
| Flash writes, battery SRAM persistence | **Done (standalone harness).** `Flash` (`flash.{hpp,cpp}`) is an AMD/JEDEC-command-set 16-bit flash for IC37 and IC79: autoselect, word/byte program (bits can only be cleared), sector erase on the bottom-boot map (16K+8K+8K+32K+31x64K, same as the OS's sector table), chip erase, F0 reset, DQ7/DQ6 polling with a short busy time counted in status reads (3 for a program, 12 for a sector erase), writes ignored while busy. Chip ID defaults to AMD `0x0001/0x2249` and is an **assumption** (`set_ids()`); the part is not named in the dump. The boot harness takes `--sram-file F` (raw 128 KB) and `--flash-file F` (raw 4 MB, IC37 then IC79): the files are loaded at start if present (wrong size = refuse, exit 1), saved atomically (`.tmp` + rename) every `--save-every N` instructions (default 20 M, 0 = only at exit), on exit and on Ctrl-C/SIGTERM. A flash file is only created once the OS has actually changed the flash (the OS has not so far), and the input `flash.bin` is never modified. `tools/flash_probe` runs the OS's own flash driver on the emulated SH-3 against the model (ID read, sector erase, word programming, second chip) | `flash_tests` 163 checks; `flash_probe` 18 checks (needs flash.bin); harness round trips checked by hand |
| Front-panel UI (`ui/`, native window) | **Done and connected to the emulator**, also as a native SDL2 window (`--panel-native`, README_NATIVE_PANEL.md), with knob sync, Piano Roll, keyboard map (`docs/PANEL_KEYS.md`). A browser page built from the owner's two panel drawings (stacked into one 646 x 539 panel): 78 keys (switch-matrix codes from `docs/RS7000_panel_map.md`), 24 knobs with rotating pointers (analog slots 0..23), the master-effect selector, 4 encoders, 2 pads, 68 LEDs, the 4-digit BPM display, the 240 x 64 LCD, SmartMedia slot, a hardware view (pots, MIDI ports), keyboard shortcuts, and a JSON/WebSocket protocol for an emulator. Without a connection it runs a demo that lights its own LEDs. `rs7000_boot --panel-port N --panel-html ui/dist/rs7000_panel.html` serves the page and the WebSocket on one port (127.0.0.1 only, other web origins refused); the harness sends LED words, the LCD (1bpp, only when it changes, at most 20 per second) and the card state, and applies keys, knobs, encoders, pads and the card to the `Panel`. `ui/README.md` has the protocol; `python3 ui/build_ui.py` rebuilds `ui/dist/rs7000_panel.html` | `ui/tests/panel_test.py` 142 checks (headless Chromium, mocked WebSocket); `ui/tests/e2e_emulator.py` 24, `piano_roll_test.py` 35, `native_panel_test.py` 33, `native_piano_roll_test.py` 21 checks (the real `rs7000_boot` and the page in Chromium, needs flash.bin); `panel_tests` covers the server (RFC 6455 vectors, framing, origin check) |

Tests: `ctest --test-dir build` runs 21 programs (about 10,900 checks), all passing; the UI and end-to-end tests are
in `ui/tests/` (Python + Playwright). A clean build from the package passes.

## What the OS does today in the emulator

Real dumps, `rs7000_boot ic37+ic79.bin --cold --style-rom ic93.bin`: console `RMSX firmware Dec 04 2002 17:24:31`,
`[SPM] SRAM is destroyed!` / `Factory Set!`, `define_inthdr`, `create_flag`, `create_semaphore`, `create_memorypool`,
`Init lcd`, `Init DAC (tentative)`, `Init MIDI work`, `init panel scanner`, `enable interrupts`, `init CDD`, `init IBM`,
`init MUM`, `init EMIDOS`, `AIEB1 is not exist`, `scsi DMA enabled`, `init vce/seq/UTL/DDT/CHM/SMD/AIT/LSM/DSK/EMM`,
fifteen `create ...` and `start ...` lines for the tasks, `[main] Bye!`, then the console menu and `CNS >`. With the wave
ROM image (`--swp-wave-image wave.bin`) the SWP30 busy loop ends, the LCD shows "Backup Battery Low" / "Autoload 1 File
Scan....", and `--key 27@250M+3M` (EDIT/ENTER, 250 M instructions in, held 3 M) dismisses it: the main screen appears
after about 400 M instructions. (Since then: a modelled backup battery, so the dialog no longer appears unless
`--battery 0`; the main screen comes up in about 8 s of unit time, a little over 1 s on the host with the JIT.)

With the V1.22 update file alone (no kernel in it) the run still ends at `init EMIDOS`: the update file lacks the first
0x20000 bytes of flash (boot code and kernel), so `TRAPA #31` is answered with a stub.

## Known uncertainties

* **On-chip peripheral behaviour** (`include/rs7000lcd/sh3_periph.hpp`, items marked [I]): written from memory of the SH7709 family, not checked against a manual. The least certain: DMAC CHCR transfer-size bits (taken as bits 4:3), RTC reset state (RTCEN and START set), WDT/BSC prescaler tables, ADC conversion time (266 / 134 Pphi cycles per channel), port control-bit encoding (01 = output), RTCSR/RTCNT/RTCOR/RFCR write keys. What *is* confirmed by the OS itself: register addresses it touches, the TMU delay recipe (TCNT2 = us*5-1, Pphi/4), and the ADC scan setup (ADCSR 0x18 then CH=3 / 7 with ADST in scan mode, results in ADDRA..D = AN0..3 / AN4..7).

* **Found with the real boot (2026-10-14), all [I]:** (a) the kernel's interrupt entry reads INTEVT2 (`0xA4000000`) as a longword, so a longword read returns the event code in the low bits; (b) the boot loader polls bit 0 of IRR1 (`0xA4000006`) after starting DMAC channel 0 with interrupts enabled, modelled as the DEI request lines in bits 3:0; (c) SCI0 TXI/RXI/ERI/TEI and SCIF1/SCIF2 levels are wired to the INTC (SCIF1 -> SCIFA, SCIF2 -> SCIFB lines; the OS programs IPRE = 0x6DD0); (d) the SCSI controller at CS5 + 0xC0000: register map and the "selection time-out" signature (INTS `0x10` + status-2 `0x20`, then IRQ1) are read off the driver, the chip is IC51 SPC7214F0B on the main board (schematic supplied: 5 address lines, SPC-IRQ -> IRQ1, SPC-DREQ/DACK to the DMAC, CN12 with built-in termination), a Fujitsu MB8660x-family controller, but no register table was available, so the bit meanings are still read off the driver and no target answers; (e) the OS's own AIEB1 detection reads PTC6 / PTG2 inputs and printed "not exist" with the pins at their latch value, so no board is modelled; (f) SWP-RES polarity, see above; (g) SWP30 register `0x30F` (bus `0xB400061E`) is a free-running sample-period counter that the OS's delay routine (flash `0x193A66`) polls, except while wave access is on (`0x10E` = `0x7000`, then it is the recording position); (h) the OS programs a second SWP30-style register file at CS5 + `0x40000..0x7FFFF` and waits for a 32-bit position that only ends if the bus reads all ones: modelled as an open bus (`OpenBus`, `--no-slave-open` removes it); (i) the SCIF TDFE flag is also set when a frame finishes with the FIFO at or below the trigger. Without it the MIDI transmit queue never drained (the firmware clears TDFE after loading the FIFO and then waits for TXI), the task that sent MIDI blocked in its delay loop, and the panel scanner stopped, so the key press was never seen.

Things I inferred rather than verified. Check these first if behaviour looks wrong.

* **SmartMedia port C bits.** The firmware reads port C data (`0xA4000124`) as
  bits 1 and 3 = card present (both high), bit 2 = busy (high); write protect is bit 7 of the 0x70 status byte [I].
  The MAME `rs7000.cpp` comment says PTC0-2 = INS/BUSY/PRT. One of the two is
  wrong; the schematic decides.
* **Card details:** the MBR layout, the CIS (first ten bytes verified against the OS's own copy), the block-address
  fields of the CIS block (0x0000, as the OS's CIS search requires) and the ECC bytes (equal to the OS's routine for 31
  vectors, `tools/ecc_probe`) are now checked against the firmware; still unchecked are what the OS writes (SAVE), the
  geometry ID table and the chip timings.
* **SED1335:** busy flag, MREAD dummy-read behaviour, cursor shape and flash rates
  are from datasheet/MAME behaviour, not hardware; internal CG ROM mode and
  dual-panel timing are not modelled.
* **CPU system side:** IRL/NMI details, IRR registers, TLB array bit layouts, the
  LDTLB way choice, and the slot-illegal list are from memory of the SH7709
  manual and Linux's SH-3 code. Event codes and IPR layout were cross-checked
  against Linux; MMUCR bits (AT, IX, TF, SV) too.
* **Timing:** the CPU is **80 MHz** (owner). Instruction cost is still a guess, 2 cycles per instruction
  (25 ns), which the harness uses for the LCD, SmartMedia, SWP30 and SCIF time bases and for the fake
  timer (TCNT ticks every 8 instructions = 200 ns, i.e. Pphi/4 at 20 MHz, as the real TMU model counts). Peripheral clock inferred as
  **Pphi = 20 MHz** (CKIO 20 MHz x4 = 80 MHz; Pphi can be at most Iphi/4): the OS's SCBRR values then give
  exactly 31250 baud on the MIDI SCIFs (N=19) and ~39000 on the console SCI0 (N=15, nominal 38400),
  with the formula `B = Pphi / (32 * 4^n * (N+1))` taken from memory of the SH7709S manual.
* **Serial pins (schematic, CPU pins 164-173):** pin 172 RXD1 = MIDI IN, pin 168 TXD2 = MIDI OUT B,
  pin 166 TXD1 = MIDI OUT A. Not connected: 171 RXD0, 170 RTS2, 169 SCK2, 167 SCK1, 165 SCK0
  (no flow control, no clocked serial). Pin 164 TXD0 is not labelled in the crop: SCI0 is the
  console, and with RXD0 unconnected it can only transmit, which matches the firmware (it only
  ever writes SCI0). The chip names a pair's RX and TX pins with the same port bit (RXD1 and TXD1
  are both SCPT2), so that is not an error.
* **SWP-RES (owner, schematic):** CPU pin CAS2L/PTE6 (port E bit 6, `PEDR` = `0xA4000128` bit 6) drives
  the net SWP-RES, which goes to pin 45 ("ICN") of IC57 (the "SSI") and to pin 234 ("ICN") of the SWP30B
  itself (its reset input; an earlier note wrongly put pin 234 on the CPU). Modelled
  as **PE6 high = reset asserted** (`Swp30Port::set_reset_line()`; while asserted register writes are
  ignored, reads return 0, output is silent, and asserting clears the chip state). **Changed 2026-10-14:**
  the first model assumed active low (the N in ICN, and `PEDR = 0` at power-up); the real boot loader writes
  `PEDR = 0xC0` at instruction ~14,000, drops to `0x80` at ~1.29 M (about 32 ms later) and only then programs
  the chip (79 register writes, all of which the active-low model dropped), so per "do exactly what the firmware does"
  the polarity is high = reset [I] (the IC57 buffer between the CPU and the SWP30 pin may invert it).
  `rs7000_boot --swp-res-low` restores the old reading. Unverified: the PECR pin-function bits (PE6 is
  treated as a plain output whatever PECR says). IC57 is modelled only as far as its wave-memory port and recording.
* **SCIF model:** status flags are latches as the manual describes them (TDFE set when a byte leaves
  the FIFO and the FIFO is then at or below the trigger, RDF when a received byte reaches the trigger,
  DR after 15 idle bit times below the trigger, TEND at end of transmission; software clears by reading 1
  then writing 0). An earlier version treated them as levels; that was changed because it differs from the
  hardware when software clears a flag while the condition still holds. The standalone `Scif` never sets
  ER/BRK/FER/PER (the MAME device sets ER/FER/PER on framing/parity errors). **INTC mapping** (from Linux's
  `setup-sh770x.c`, not the manual): block at `0xA4000140` = vectors `0x880/0x8a0/0x8c0/0x8e0`
  (ERI/RXI/BRI/TXI), IPRE bits 11-8; block at `0xA4000150` = `0x900/0x920/0x940/0x960`, IPRE bits 7-4.
  The harness routes the SCIF interrupts to its INTC (SCIFA / SCIFB lines [I]).
* **Memory map:** SDRAM size (8 MB mapped), battery SRAM (128 KB at
  `0x18000000`) and the CS5/CS6 latch addresses are as seen in the firmware;
  other CS5/CS6 devices are plain read-back latches.

* **SWP30B integration guesses.** Wave ROM = IC65 (low 16 bits) + IC68 (high 16 bits), 8 MB
  each (MU-100 style, unverified: dump order may differ); sample RAM is at the
  **top** of the chip's DRAM window (start = `0x2000000` - size/4), decoded from the firmware's own
  probe routine (`docs/SWP30_MEMORY.md`). The emulated unit has 4 MB soldered (IC74/IC77) and
  2 x 32 MB SIMMs (soldered RAM then ignored) = 64 MB at `0x1000000`, per the owner; IC58 (4 Mbit x16)
  is the 512 KB reverb RAM, not sample RAM; the MEG sine table is a
  computed stand-in (LFO shapes slightly off); SWP30 register window is halfword-wide at
  `0x14000000`, byte accesses are read-modify-write; the SSI (`+0x40000`) is modelled as far as its wave-memory
  port and recording path (not its digital-audio router). The MU2000 native-effects layer is deliberately not used.
* **LFO rate register.** The RS7000 reading of slot 0x0A bit 13 (a x8 range bit, from one RS7000 voice) conflicts with
  S-MU2000's MU2000 measurement (a 6th step bit). See `third_party/s-mu2000/README.md`; one more RS7000 voice with step
  codes 0x20-0x3F would settle it.
* **Instruction timing.** 25 ns per instruction is a guess; it sets how long CPU-bound work takes (for example the
  ~6 ms the OS needs at a section switch, `docs/TIMING.md`). A measured switch latency on the unit would calibrate it.
* **Bus overlap rule:** regions are matched first-mapped-wins; map narrow devices before
  catch-alls (the harness maps SWP30 and LCD before the CS5 latch region).

## To-do

Ordered roughly by how much each unblocks. Effort: S = hours, M = a day or two,
L = a week or more.

### 1. Get the OS past `init EMIDOS` -- done with the real dumps (2026-10-14)
- [x] **Kernel**: the real HI7700 kernel from the IC37 dump runs; no service model needed on the `--cold` path.
- [x] **Real TMU with interrupts**, **interrupt handler install** (the kernel does it): working in the cold boot.
- [x] **Boot ROM path** (flash `0x0`-`0x20000`): dumped by the owner; the loader's BSC/DMAC/WDT sequence runs on the peripheral models.
- [x] **SCSI scan** at `init EMIDOS`: minimal controller model (`SpcStub`); since 2026-10-15 a full controller + image-backed drives (`docs/SCSI.md`).
- [x] **Wave ROM** supplied (`wave_words_lo_hi.bin`, `--swp-wave-image`); the OS's busy loops end (see findings (g), (h)) and boot reaches "Backup Battery Low".
- [x] **Key input in the real boot**: `--key CODE@START[+HOLD]` presses a panel switch; EDIT/ENTER (`0x27`) closes the battery dialog and boot reaches the main screen. Needed the SCIF TDFE fix (finding (i)).
- [x] **First sound** (2026-10-15): after the dialog, `--key 00@330M+3M` (KEYBOARD) then `--key 08@360M+30M` (TRACK 1 = K) makes the SWP30 key on a voice (2nd key-on, output peak ~13000, a 0.5 s decaying broadband burst at the moment of the key press; without the KEYBOARD press nothing sounds, and the MIDI OUT A stream is unchanged apart from active sensing). **Update (byte-order fix):** the OS keys on voice 0 with start `0x40003E61`, loop 0, address `0x400A9573` = flash waveform directory entry 342/701 (pcm12, 15969 samples, one-shot, root 60); its samples now arrive bit-exact, and the output is a decaying one-shot (spectral flatness 0.013, was 0.135 when it was scrambled). That waveform is itself noisy (lag-1 0.45), so a bright percussive hit is the expected sound; whether it is the right instrument for that key still needs the owner's ear.


### 2. Peripherals the OS needs to be useful
- [x] **MIDI in the standalone harness**: SCIF interrupts go to the INTC; MIDI IN / OUT A / OUT B connect to the
      computer's MIDI ports (`--midi-*-port`) or the page's Web MIDI.
- [x] **SCI0 (console, `0xFFFFFE80`)**: modelled (standalone `Sci`, MAME `sh7709s_sci_device` wired to an RS-232 port `cns`, vectors 0x4E0/0x500/0x520/0x540, IPRB[7:4]). Open: which header TXD0/RXD0 reach on the board; whether FER/PER still copy the byte into SCRDR; the SCPT pin multiplexing (SCPCR) the OS never touches.
- [x] **Front-panel hardware and host UI**: see the Front panel rows above; the scan and LED tasks run in the full boot, and live runs are paced to real time. Open: confirm the unverified polarities (encoder direction, card detect, selector contact order) on the unit.
- [x] **RTC, WDT, DMAC, BSC/refresh registers**: modelled well enough for the loader, kernel and OS (see the table).
- [x] **ADC** inputs: the pots and the backup battery (`--battery VOLTS`) read real values.
- [x] **Flash programming** (command sequences for the on-board flash) and
      **battery-backed SRAM persistence** to host files (standalone harness; see the table).
      Open: confirm the chip part number / IDs, and decide whether MAME should model IC37/IC79 as
      flash devices (the MAME driver keeps them as ROM; its 128 KB SRAM is already `nvram`, which
      MAME saves under `nvram/` by itself).

### 3. Sound
- [x] **SWP30B core** (L): vendored from S-MU2000 (`third_party/s-mu2000`, see its
      `NOTICE.md`), wrapped as `Swp30Port`, mapped in the harness, tested.
- [x] Wave ROM dump in (`--swp-wave-image`). **Fixed 2026-10-15:** the ROM dumper ([Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper), then rs7kdump) writes each 32-bit word big-endian (`to_bytes(4, "big")`; "lo_hi" in the file name is the console's print order). The harness used to pass the file to the core, which reads little-endian words, so every 16/12-bit sample was byte-scrambled (lag-1 smoothness ~0.01 = white noise). It now byte-swaps on load (`Swp30Port::set_wave_image_be`; `--swp-wave-le` keeps the old behaviour for an LE image). Checked: the core's own fetch (`decode_wave`) gives samples bit-identical to an independent decode of the flash waveform directory for 100 waveforms (25 each of pcm16/pcm12/pcm8/delta); test `big-endian wave image` in `swp_tests`. The OS's accesses to it behave
      (the L/H interleave is the one `set_wave_rom` assumes; whether the voices read the right data is untested until sound plays).
- [x] **Sample-RAM size probe** (S): `SmiPort` (IC63, `0x18040000`, 8 byte registers; register 1 = `0x10` | one-hot geometry) and an SMI-keyed view of the sample DRAM in `Swp30Port` (flat for the geometry that matches the installed RAM; a bit-10-aliasing scratch view for 20 MB under geometry 32 and 12 MB under geometry 16; hidden otherwise), from the owner's probe analysis (`docs/RS7000_sample_RAM_probe.md`, `tools/ram_probe_model.py`). The unmodified OS routine (flash `0x193C48`) run by `swp_probe` now reaches all five outcomes (0/8/16/32/64 MB of SIMMs -> flag 0x00/04/08/10/20). The alias/hidden behaviour is the behaviour the probe needs, not a derivation from the real controller and SIMM geometry. **Not ported to the MAME driver**, which keeps the unit's 64 MB flat (the probe gives 0x20 there).
- [ ] **IC57's remaining functions** (M). Done: the SWP30 init and SWP-RES release are observed in the cold boot,
      and the wave-memory port and recording path are modelled (entries below). Still open: its digital-audio router
      and sampling inputs. IC57 is a **gate array,
      SLA512TH (owner)**: a customer-specific logic part, so there is no datasheet to find (the "SLA" prefix
      matches Epson's SLA-series CMOS gate arrays, which is only a guess at the maker); its registers can only be
      inferred from how the firmware uses `0x14040000` (offsets such as 0x204/0x20e/0x27c/0x33c), by tracing
      the writes once the OS runs, and from what it is wired to on the schematic. A pin-level reading of the
      schematic and a survey of the firmware's register use are in `docs/SSI_IC57.md`: it is a CPU-bus slave with
      an interrupt output (IRQN), a digital-audio router, and a wave-memory interface (25-bit HMA/LMA, 16-bit
      HMD/LMD, RAS/CAS/WE/OE); the firmware programs address/length pairs, starts with a command at `0x206` and
      polls `0x7FE`. **Until it is modelled, those polls can hang the OS** (a read-back latch never sets the
      "done" bits), so give `0x7FE` a ready value first. **IRQN** goes through IC29 (74LV245, B to A) to the CPU net `IRQ0`, SPC-IRQ to IRQ1, the LCD line pulse (LP) to IRQ2, RES-A to RESETP (owner, schematic);
      `DAC-RES` is on PE7 and PTG3 is an input (DIRCDO), correcting the earlier `PTG3 = DAC-RES`; see `docs/SSI_IC57.md`.
- [ ] A MEG pass-through program so DAC output can be tested without firmware effects (S).
- [ ] Real MEG sine table if it can ever be read out (S).
- [x] **Live audio output to the host** (2026-10-15): `AudioOutput` (`include/rs7000swp/audio_out.hpp`: lock-free ring, audio thread, PulseAudio via dlopen, command pipe, null device), browser streaming over the panel WebSocket ("RSA1" binary blocks, AudioWorklet player in the page), real-time pacing (device clock, or wall clock via `RealtimePacer`), MASTER VOLUME applied to live outputs. Verified bit-exact through PulseAudio 16.1, `cmd:` and the WebSocket; `audio_tests`.
- [x] **Speed** (2026-10-15): 0.58x -> 1.2-1.3x real time on a 2-vCPU VM with byte-identical results (same WAV, same LCD PNG, same log): bus page table for plain RAM/ROM pages (`Sh3Bus::resolve_page`, first-mapped-wins preserved), INTC poll result cache (generation counter), instruction-fetch page cache (MMU off; checks SR.MD, MMUCR.AT and the bus epoch on every fetch), one try block per `run()` batch. `speed:` line at the end of every run.
- [x] **SWP30B driver vs S-MU2000** (2026-10-15, `docs/S-MU2000_COMPARISON.md`): sample-accurate register timing (sync on access, bit-identical to lock-step), integer sample grid, optional MU2000-measured write wait states (off), upstream `swp30_jit.cpp` refreshed. MEG JIT confirmed on (8x on rendering).
- [x] **SH-3 JIT** (2026-10-15, `docs/SH3_JIT.md`): S-MU2000's SH-2 block JIT ported to the SH-3 (x86-64): native ALU/memory/branch forms incl. delay slots, interpreter helpers for the rest, write-watched code pages (the OS runs from SDRAM), exact instruction count, block chaining. Cold boot **6.26x real time (was 1.11x)**, WAV/PNG/log byte-identical to the interpreter and the previous release; `jit_tests` (differential fuzzing + targeted cases); `--no-jit` / `RS7000_JIT=0`. TRAPA no longer thrown as a C++ exception (interpreter 1.11x -> 1.34x).
- [x] **SH-3 JIT: interrupt entry/exit, division, BT/S native** (2026-10-28, `docs/SH3_JIT.md`): `LDC SR`/`RTE`/control and banked register moves, `DIV0S`/`DIV1`/`ROTCL`/`ROTCR`, `BT/S`/`BF/S` with native slots, direct calls for the remaining ALU forms. AUTOLD 4.69x -> 6.42x real time (SH-3 CPU time 9.7 -> 6.2 s), interpreter share 18 % -> 3 %, WAV/MIDI byte-identical; `RS7000_PERF_MAP=1` for `perf`.
- [x] **Piano Roll in the native window** (2026-10-30, README_NATIVE_PANEL.md "Piano Roll"): the page's Piano Roll as an SDL window of its own, from the native panel's toolbar button, with the same messages, mouse and keys, lanes, play head and undo; its place, snap and lanes kept in `rs7000_panel.ini`. `ui/tests/native_piano_roll_test.py` 21 checks (Linux, and the Windows build under Wine).
- [x] **SWP30 render thread** (2026-10-28, `docs/SWP30_THREAD.md`): the tone generator renders on its own thread (default on 2+ cores, `--swp-thread 0` off); commands in order, the chip taken by whoever needs its state, so the output is byte-identical to one thread. AUTOLD 6.8x -> 8.6x real time. `tools/swp30_replay` + `RS7000_SWP_RECORD` benchmark the chip alone.
- [x] **Plug-in 0.9.7** (2026-12-24): dropout counts in Setup; a project save no longer mutes the sound (the machine is held a few ms, `Machine::capture_state`); Setup option to render the SWP30 on a second core, off by default; the card is written back to its folder by itself; Cold boot and Write back now removed, Apply and reboot asks first (README_VST3.md).
- [x] **SH-3 JIT: arm64 back end** (`src/sh3_jit_a64.inc`, docs/SH3_JIT.md): byte-identical to the interpreter, `jit_tests` 199/199 on arm64.
- [x] **SH-3 JIT: register caching on arm64** (docs/SH3_JIT.md). Not on x86-64.
- [x] **AIEB2 I/O expansion board** (2026-10-15, `--aieb2`): presence loopback (control latch 0x18140000 bit 5 -> PG2 inverted; firmware 0x8C114D98), serial control decode, AS1..AS6 = MELO 8..13 and DIGITAL OUT = MELO 14/15 (measured through OUTPUT SEL), scale MELO >> 6 (digital out = main output level), 8-channel WAV (`--aieb2-wav`), monitor mix (`--aieb2-monitor`); DIGITAL / OPTICAL appear as sampling sources. Digital *input* audio not yet fed (needs the IC57 sampling path).
- [x] **Piano Roll** (2026-10-18): the browser panel's Piano Roll window shows and edits the phrase of the current pattern track. It opens with EDIT, and its edits are written into the OS's pattern memory: block heap 0x8C400000 with chains at 0x8C50CC50, working pattern trailer 0x8C526C8A, stored copy via 0x8C525C58 (docs/PIANO_ROLL.md). `piano_roll_tests`, `ui/tests/piano_roll_test.py`.
- [x] **Fast LOAD / SAVE** (2026-10-17): the card ready wait, card page read/write, SmartMedia ECC, sample upload loop and SCSI driver wait run natively (`src/fast_io.cpp`, `Sh3Cpu::add_native`, which keeps the JIT on), each checked against the OS's code before use and by `tools/fast_io_probe` (registers, RAM and device accesses identical). Card LOAD 2-10x faster, SAVE 3.7x, SCSI LOAD 1.4-1.6x in emulated time; the same sample DRAM; `--no-fast-io` turns it off (docs/FAST_IO.md). I/O turbo: while the OS loads or saves, live runs are not paced to real time and play silence (`--no-io-turbo`).
- [x] **IC57 wave-memory port** (2026-10-15): loading patterns / ALL files with samples no longer hangs at "Loading..."; the sample data reaches the SWP30's DRAM where the voices read it (docs/SSI_IC57.md).
- [x] **Voice EQ** (2026-10-15): the six per-voice "IIR1" registers (slots 0x20-0x2A) are one second-order section (b0 0x24, b1 0x20, b2 0x22, a1 0x26, a2 0x28, all 3.13; 0x2A unused), worked out by running the OS's own EQ-coefficient routine (RAM 0x8C17D9BC) on the emulated CPU (Thru = 0x1000, Boost 6/12/18 = 0x2000/0x4000/0x7FFF; a 0 dB EQ gives b1 = -a1 b0, b2 = -a2 b0). The MAME reading (two chained first-order stages, 0x2A a gain) made presets such as "Saw 1 A" unstable: distortion and clicks, and, through the effects loop, the full-scale clipping after loading the owner's AUTOLD_1. Both are gone; voices are now ~12 dB quieter than before, because the stale 0x2A value no longer multiplies them (absolute output level vs the real unit not yet calibrated).
- [x] **Filter cutoff and headroom** (2026-10-15), calibrated against the owner's resampling of "Saw 1 A" (LPF24, C3, cutoff -64/-32/0/+32/+63 at resonance centre, -64/0 at resonance -64; recorded inside the unit, no converters): (a) the cutoff coefficient is 2k^2, not k (k = ((0x101 + mantissa) << exponent) / 65536), so the cutoff moves two octaves per exponent step; with k the knob swept half as far and -64 left the filter at ~290 Hz where the unit is silent; (b) the filter output keeps 18 dB of headroom above full scale instead of being clamped there, which had turned the resonant peak into clipping products (a flat floor 30 dB down above the cutoff). With both, the harmonic levels of the emulator match the recording within 1 dB at every setting down to -80 dB (`swp_tests` "filter headroom"; `--pot SLOT=VALUE@START` added to set knobs from the command line). The absolute level was 6 dB low until 2026-10-18 (see "Output level").
- [x] **Portamento on mono parts** (2026-10-15): with Portamento Fingered / Full-time, an overlapping note turned into low, distorted noise. The OS starts the new voice's pitch-EG level from the old voice's current value, read through internal port 4 (select 0x4E = 0x400 | voice, read 0x4F; RAM 0x8C1798A2), and adds 0x2000: the low 14 bits there are offset binary. The emulator returned two's complement, so "no offset" became -8 octaves and the pitch wrapped to the top of the range. Now the note glides (`swp_tests` "pitch EG readback"; `--midi HEX@INSN` added to send MIDI bytes at an instruction count, e.g. `--midi B07E01B04140@1660M --midi 903C64@1700M`).
- [x] **Pitch EG speed** (2026-11-03), calibrated against the owner's RS7000 resampling of PEG (TriSineA, PEG ATTACK 0 / 10 / 20 / 30 / 63 sent as system exclusive, C1 and C3 each): the emulator's pitch EG ran four times too slowly. OS V1.22 sets bit 15 of slot 0x0B on every rate it writes; with that bit the chip steps through the table 16 steps faster (RS7000 patch 16; S-MU2000's -16, tuned on MU2000 voices, stays for rates without it). The ten pitch curves now match within 0.3 cents rms (from 53). `--midi-thru-a` connects MIDI OUT A to MIDI IN, as the owner's cable did. `docs/PEG.md`, `swp_tests` "pitch EG rate range bit".
- [x] **Voice LFO: rate range bit and LFO -> filter** (2026-10-16), calibrated against the owner's RS7000 recording of "Analog Bubble" (SFX1 64/6/23, pattern TEST3, C2 then C3): (a) slot 0x0A bit 13 is a range bit: with it set the low five step bits count in eights (the OS speed table at flash 0x30FDBC runs 00..1F, then 24..3F, monotonic only read this way); the voice writes 0x28 = step 64 = 10.8 Hz, the emulator ran it as step 40 = 6.7 Hz; (b) slot 0x0B bits 6-0 are the LFO -> filter depth (built by the OS's LFO routine with the step and the pitch / amplitude depths; the high byte stays the pitch-EG rate). The LFO pulls both stages' 11-bit cutoff field down by (state x depth) / 1024. With both, the cutoff swing is 2.22 / 2.37 octaves on C2 / C3 (unit 2.31 / 2.49), median brightness 680 / 1014 Hz (unit 689 / 938 Hz), wobble shape correlation 0.99; before, the depth was ignored and the voice barely moved (`swp_tests` "LFO rate and filter depth"). Open: only one voice measured, so the scale and the one-sided direction rest on it; voices with LFO step codes 0x20-0x3F now run faster than before.
- [x] **Filter types of OS V1.22 (HPF12, BPF6, BEF6, Dual, "+")** (2026-10-18), calibrated against the owner's RS7000 recordings of 11 types (C3 saw, cutoff -64/-32/0/+32/+63, resonance centre and -64). The OS's type table (flash 0x32CAE0 via the map at 0x38020D) gives these types stage-2 modes 3/7/b/f. They were run as order-2 IIR filters: HPF12 was ~27 dB too quiet with its cutoff stuck near 7 kHz, and BPF6's cutoff did not move. They are resonant Chamberlin stages (L/B/H/N) fed by the block's input; the block then sums filter 1 (at the slot-01 level, ff = muted) and filter 2. HPF12 and BPF6 now match the unit within 0.5 dB per harmonic, and the other types (including BPF12D, from a second recording) are unchanged and within 1 dB above the noise floor. Also fixed: a double scaling in stage-2 mode e. Open: HPF24D at +63 (a precision floor at -70 dB in the unit); BEF6 and the Dual types are not recorded. See `docs/FILTERS.md` (`swp_tests` "filter modes 3/7/b/f").
- [x] **Resampling / IC57 recording** (2026-10-16): sampling with SOURCE = STEREO OUT RESAMPLING hung at "Waiting For Trigger..." because IC57's record registers read as all ones (the meters and the level trigger saw a level of 1; the record addresses never moved). IC57 now records the tone generator's output into sample memory: streams A (0x33C / 0x35C) and B (0x37C / 0x39C), 0x204 bit 1 = stereo / bit 0 = B only, 0x206 bit 0 = run (addresses latched), bit 1 = loop (the ring the OS keeps while it waits for the trigger); one-shot recordings stop at start + 2 x count, which the OS polls for; 0x3E0 / 0x3E2 / 0x3E4 = left / right / mono peak since the last read. The boot-time 442-frame recording (RAM 0x8C16F0F8) now really runs. With the owner's steps (TEST3, MEASURE trigger, punch 002->END) the OS triggers at bar 2, records to the end of the pattern and returns to the pattern screen (`swp_tests` "IC57 recording"). Note: pressing OK on Sampling Setup makes the destination track (TR01) play the new, still empty sample kit, so with TEST3 track 1 is silent while it records (the OS's own choice, RAM 0x8C144C4C path).
- [x] **Resampling: sound on the record page** (2026-10-16): with SOURCE = STEREO OUT RESAMPLING the OS writes IC57 0x004 = 0x0A6E (0x006E with A/D INPUT, 0x002E otherwise) and mixes the whole tone generator to serial outputs MELO 0/1 instead of the DAC pair (measured: MELO 14/15 carry the mix in normal play, MELO 0/1 on that page). IC57 records that pair and passes it to the outputs; the emulator now does the same (0x004 bit 11), so PLAY on the record page is heard and recorded (TEST3 with TR02 as destination: output and recording at the normal-play level). Note: OK on Sampling Setup gives the destination track the new sample kit (RAM: track 1 voice 3F 06 16 -> 40 00 00, the old one kept at 0x8C5177D4), so that track itself is silent while recording.
- [x] **Resampling with TYPE = Mono L** (2026-10-30, model corrected 2026-10-31): recorded nothing (WAIT TRIG forever, empty meters) while Mono R and Stereo worked. Cause: at power-on the OS checks which stream is left (it records a test signal on MELO 0 with stream A alone); the emulator's A recorded the DAC mix, the test failed, and the OS assumed the swapped wiring. IC57 now records MELO 0 / 1 as A / B in every mode, the test passes and all four types record the right side from both sources. See `docs/AUDIO_INPUT.md` ("Channels").
- [x] **Sampling input in the plug-in** (0.9.6): an optional stereo "Audio In" (aux / side-chain) bus feeds `Machine::audio_input`, which gives the A/D converter its frames while the OS has the A/D input open (MELI 0/1, as `--audio-in`); the input is heard on the outputs meanwhile. Checked: `machine_audio_in` (a 1 kHz sine reaches the outputs only while the A/D input is open, the same level at any block size and with the SWP30 thread), the plug-in's host test with the bus on (sound unchanged). **Not checked:** sampling through the OS's record page from the plug-in in a DAW; how each host routes an instrument's aux input. `docs/AUDIO_INPUT.md`.
- [x] **Sampling input** (2026-10-31): `--audio-in` feeds the SAMPLING INPUT (A/D converter, SWP30B MELI 0/1) from a recording device (`wasapi`, `wasapi-loopback`, `pulse`), a program (`cmd:`), a WAV file or a test tone; `--audio-in-gain`, `--audio-in-monitor`, `--audio-in-through`. The OS routes it by TYPE through the SWP30's mixer to MELO 0/1, which IC57 records. Checked: all four types from a WAV file (right channel and frequency in sample memory), live from a command and PulseAudio on Linux, WASAPI under Wine. Note: TRIGGER LEVEL 64 = half of full scale. `docs/AUDIO_INPUT.md`; `audio_tests` (input), `swp_tests` "IC57 recording".
- [x] **Panel drawings and toolbar** (2026-11-02): the owner's redrawn `ui/src/panel_top.svg` / `panel_bottom.svg` (no Yamaha logo in the source any more; the case ends right under the track row, with the SmartMedia slot moved up under the CARD label: the panel is 504 units high instead of 543). The toolbar (page and native window) moved from a bar above the panel into the empty strip above MASTER EFFECT / SAMPLING, so the panel gets all of the window's height; full screen keeps it and shows the whole panel. The card follows the slot. Knob pointer indices in `ui/controls.py` are 12 lower (the logo's paths are gone). `ui/tests/panel_test.py` 147 checks, `native_panel_test.py` 34, `native_piano_roll_test.py` 21, `piano_roll_test.py` 35.
- [x] **iPad app** (2026-11, contributed by [charlesvestal](https://github.com/charlesvestal)): `ios/app/` builds a standalone iPad app (Xcode via CMake) that renders the RS7000 in the audio callback (`AVAudioEngine`, 44.1 kHz, 128-frame I/O buffer), shows the browser panel in a web view served on 127.0.0.1, connects every CoreMIDI source to MIDI IN and offers an "RS7000" MIDI destination; ROMs imported from Files, the SmartMedia card is a folder in Files, SRAM and flash saved every 5 minutes and in the background. Tested on an iPad. The SH-3 is interpreted on iOS (no JIT allowed). Underneath: `rs7000lcd::Machine` (`include/rs7000lcd/machine.hpp`, target `rs7000machine`), the whole RS7000 as a library rendered block by block with MIDI IN at its sample; `Swp30Port::set_exact_ops` and SCI0 synchronisation make its output independent of the block size (off in `rs7000_boot`, whose output is unchanged); `tools/machine_render.cpp` and `ios/bench/` time it. See [README_IOS.md](README_IOS.md).
- [x] **Output headroom** (2026-11-02): the outputs clipped 6 dB before the unit's. The owner's CLIPTEST recordings (resampled and from the analog outputs, with and without MULTI COMP) show the same signal on both, with resampling flat-topping at 0 dBFS and the analog outputs clean up to +5 dB. The emulator's resampling already matched the unit's exactly (the same 3341 flattened samples); its outputs used that scale too. Now they take DAC >> 2 (6 dB lower, the chip's whole range) and match the analog take within 1 dB; resampling is unchanged. `Swp30Port::on_frame` works on the resampling scale, unclamped. `rs7000lcd::Machine` (iPad) now also records MELO 0/1, as `rs7000_boot` does since 2026-10-31. `docs/OUTPUT_LEVEL.md`, `swp_tests` "output headroom".
- [x] **SWP30 core refreshed to S-MU2000 `21f09d2`, 2026-11-08:** tarboh's filter cutoff glides (his items 40, 41)
  ported on top of the RS7000 filter changes (`third_party/s-mu2000/README.md`, change 17). On the RS7000 the OS
  writes the glide codes too, so that each cutoff change arrives in about 0.1-1 ms; the AUTOLD pattern changes by
  -39 dB rms. Not yet compared with a recording of the unit.
- [x] **Filter and volume glides, 2026-11-14** (`docs/GLIDES.md`, SWP30 core change 18): the OS reads where each
  voice's cutoff and volume glides are (SWP30 internal ports 1-3, which read 0) and picks the glide rate from the
  distance, from two tables in its flash (`0x30FABC`, `0x30FCBC`, found by matching the codes it chose). The ports
  now answer, and the voice volume glides too (slot 05 bits 8-11; the rate per code is inferred). Cutoff changes now
  take about 10 ms, as the OS's table intends, instead of 0.1-1 ms. Not yet compared with a recording of the unit.
- [x] **Idle fast-forward, 2026-11-14** (`docs/IDLE.md`): the OS's idle task keeps waking the sequencer task, about
  7,300 rounds a second while playing, mostly kernel code. Rounds after which no interrupt has come are skipped: 52 %
  of the instructions; 19 % less host time with the JIT, nearly twice as fast interpreted. Notes at the same time from
  the MIDI clock. On in the plug-in (Setup, "Lower CPU use") and the iPad app; `rs7000_boot --idle-skip`.
- [x] **Sequencer timing audit, 2026-11-14** (`docs/TIMING.md`): measured the reference's way (key-ons against a
  straight grid), the drums alone at 1x give RMS 0.28-0.30 ms, largest 2.9-3.6 ms, against the unit's 0.25 / 2.7 ms.
  The largest deviations are notes held back by the LCD's redraw: between MIDI clocks only the idle loop wakes the
  sequencer task. New option **tick wake** (every sequencer tick wakes it; the plug-in's "Tighter timing", on by
  default; `rs7000_boot --tick-wake`): 0.23 / 1.7 ms at 1x, 0.23 / 1.7 ms with all 16 tracks at 2x.
  **The plug-in's defaults are now 4x CPU speed, Lower CPU use and Tighter timing:** 0.14 / 1.2 ms with all 16
  tracks, for less host CPU than 1x alone. The iPad app (interpreted) stays at 1x with both options on.
- [ ] **Tried and dropped, 2026-11-14:** running the sequencer task above the sound driver (priority 3 or 2 instead of
  4, set at `cre_tsk`) to shorten the style-change stall. Playback broke: 211 of 906 note-ons were sent.
- [ ] **FOOT SW jack:** PTG1..0 is read and changes the OS's state, but no foot switch function could be triggered
  yet (`docs/RS7000_panel_map.md`, section 7). Not wired.
- [x] **Plug-in 0.9.1, 2026-11-14** (README_VST3.md): **CPU speed** in Setup (1x by default, 2x, 4x; saved with the
  project): the emulated CPU runs faster while timers, MIDI and the SWP30 keep real time, so the sequencer's stall on a
  style change shrinks (at 4x to about 7 ms, the OS's own scheduling floor). **CLAP** beside the VST3 on Linux
  (2026-11-09) and Windows, through clap-juce-extensions. One GitHub workflow (`.github/workflows/plugins.yml`) builds
  and packs the Windows, macOS and Linux plug-ins, and attaches them to a tag's release. The macOS AU and VST3 are
  tested as working on a Mac.
- [x] **Plug-in, 2026-11-07** (README_VST3.md): the Piano Roll in its own window (scaled with the panel, Size 75-300 %, opens
  with every EDIT while its menu item is ticked); I/O turbo (card loads about five times faster); the whole machine saved
  with the project (CPU, peripherals, SDRAM, SRAM, sample RAM, SWP30; `machine_state_test` checks that a restored run
  plays the same samples as an unbroken one); an optional battery SRAM file and the MASTER EFFECT knobs kept for new
  instances; version 0.9.0 and a GitHub link in the menu; macOS VST3 and AU builds (now `.github/workflows/plugins.yml`).
- [x] **The menu and the redrawn panel** (2026-11-04): the owner's redrawn drawings move TRANSPOSE / CAPS beside OCT UP, MUTE / SOLO (and its LED) left of the SECTION keys and TRACK SELECT left of the TRACK keys, and drop the toolbar strip and the card slot. Every version (browser page, iPad app, panel window, VST3) now has one menu behind the icon left of MASTER EFFECT, with Card in it; in the page and the window it has **Emulator setup** (ROM files, audio output, MIDI ports: switched at once, new ROM files save and restart), kept in `rs7007_setup.ini`. Charles's finish (knob pictures, key depth, grooves, no case outline) is in all of them. README_NATIVE_PANEL.md, ui/README.md.
- [x] **MULTI COMP** (2026-11-03): disassembled (`docs/MULTI_COMP.md`, `tools/meg_dis.py`, `tools/meg_sim.cpp`): a three-band compressor (crossover at about 155 Hz and 2 kHz, peak envelopes, gain curves the OS writes into the reverb RAM, a sine-shaped soft limiter). The MID band's envelope read the HIGH band's attack/release sign and hardly compressed; the SWP30 core now gives the multiplier's conditional source (m1 source 2) the latched sign three steps late, as register writes land (RS7000 patch 14, `swp_tests` "MEG conditional multiplier source", JIT and interpreter bit-identical). With the band knobs at 0, as on the owner's unit, CLIPTEST matches his analog takes within 0.21 / 0.18 / 0.56 dB rms at threshold -10 / 0 / +10, and CLIPPANL and CLIPBAND within 0.5 and 0.1 dB. CLIPREL (gain recovery after loud bursts) confirms the rule against the one alternative that fitted the level takes (0.37 against 2.69 dB rms). `--swp-dump-meg` also writes the registers and the reverb RAM.
- [x] **Knob sync** (2026-10-16): the panel's knobs show the values the OS holds for the current track and knob mode (SEQUENCE PLAY FX select, AMP / FILTER / PITCH). The OS keeps every knob parameter per track; `KnobSync` reads them (current track 0x8C527B0E, modes 0x8C507ED6 / 0x8C507ED9, track blocks 0x8C520C00 + 0x52 x track and 0x8C527300 + 0x5C x track, all found by sweeping each knob in every mode) and moves the emulated knob there, writing the scan's copies too so the OS sees no turn; the page redraws it (`{"t":"pot"}` / `{"t":"pots"}`). On with the panel page, `--no-knob-sync` / `--knob-sync` / `--knob-log`. Not synced: the four MASTER EFFECT knobs (global, ranges depend on the effect) and song-mode tracks. See `docs/KNOB_SYNC.md` (`knob_sync_tests`; browser check with TEST3: cutoff, track switch, AMP / FILTER / PITCH).
- [x] **Output level** (2026-10-18). The emulator was exactly 6.0 dB quieter than the unit. Measured with the owner's resampling of pattern RESAMPLE on both: TriSineA at C2, C3 and C5, filter bypassed, no master / send / insert effects, no EQ. The peaks were 0.1094 against 0.2189. The 16-bit output now takes the core's value one bit higher: the DAC path >> 1 instead of >> 2, and MELO >> 5 instead of >> 6 for resampling and the AIEB2 outputs. The DAC output and the resampled sample now match the unit within 0.1 dB at all three notes, with the same peak (0.2189). The gain sits after the voices' filters, so the filter fits, which were all made relative to the output level, are unchanged. In the TESTFILT LPF24D / HPF24D session the unit's recording was 12 dB louder; 6 dB of that is this, and the other 6 dB came from that session's settings.
- [x] **Cutoff curve between octaves** (2026-10-18), measured against the owner's TESTFILT resamplings with BPF12D (C3), LPF24D and HPF24D (C2), on the unit and the emulator. The resonant peaks fall exactly on the octave points of the cutoff field and up to 10 % lower in between, the same on all three types. The cutoff coefficient's k is now bent a third of the way from linear to exponential in the mantissa. Peaks are within 2 % (rms log error 0.049 -> 0.017). Per-step mismatch summed over 84 steps: BPF12D 156 -> 99, LPF24D 177 -> 124, HPF24D 141 -> 87 (pkg35: 314 / 490 / 252). See `docs/FILTERS.md` ("Cutoff curve between octaves").
- [x] **Filter saturation (BPF12D at high resonance)** (2026-10-18), measured against the owner's resampling of TESTFILT on the unit and the emulator: C3 saw, BPF12D, 7 resonances x 12 cutoffs. At resonance +20 and above, the unit hard-clips the filter output at a fixed level (flat-topped waves). The filter block now saturates at 24 bits signed (+-2^23), like the IIR1 block; it used to keep 2^25. The clipped steps now match within 0.1 dB, and the total per-step difference halves (317 -> 156). Open: a few high-resonance steps where the resonant peak sits one harmonic higher, or where the emulator clips lightly and the unit doesn't. See `docs/FILTERS.md` ("Saturation at high resonance"; `swp_tests` "filter headroom").
- [x] **Knob sync no longer stops recorded controllers** (2026-10-18). Owner's BLACK_RA, section A, track 9 (a CC 74 sweep in all 16 bars): with track 9 selected, the sweep stopped one or two bars after every PLAY. The CC moves the track's cutoff (T+49), so knob sync moved the CUTOFF knob. Moving the emulated potentiometer and patching the OS's scan bytes raced the OS's knob scan: it caught old and new readings 4 counts apart, took that for a turn, and a turn stops the recorded controller. The sync now only moves the knob as drawn (`KnobSync::shown`), and the potentiometer moves only when the user turns it. The cutoff values over 20 s of play are now identical with and without the sync; a real turn (`--pot`) still takes over (`knob_sync_tests`).
- [x] **Panel keys reworked** (2026-10-18), page and window. QWERTYUIOP = SECTION A–J and ASDFGHJKL ZXCVBNM = TRACK 1–16; the letters are alphabetical (as printed on the RS7000) only on JOB 26 PHRASE NAME, JOB 36 STYLE NAME and the SAVE FILE NAME page, which the emulator detects from the OS's page byte `0x8C507803` (`0x4B` / `0x55` / `0x1C`) and sends as `{"t":"naming"}` (an ABC keys badge shows it). New keys: Backspace TRANSPOSE, F5 MUTE/SOLO, F6 STORE, F7 SCENE, F8–F12 MEMORY 1–5, [ ] \ RETURN TO ZERO / STOP / PLAY, ; REWIND, Tab PATT CHAIN, Ctrl TRACK SELECT (held). Clicking an encoder presses the F key above it. The Ctrl x10 for encoders is gone (SHIFT does that on the unit); the knobs' fine adjust moved to Alt. The Switch matrix box is removed from the hardware view. See `docs/PANEL_KEYS.md` (`ui/tests/panel_test.py`, `ui/tests/native_panel_test.py`).
- [x] **MASTER EFFECT knobs and type kept between sessions; panel colours and LCD look** (2026-10-18). The page (localStorage) and the window (`rs7000_panel.ini`: `fx`, `mfx1`..`mfx4`) remember the effect type and the four MASTER EFFECT knobs. On start the emulator sets the type, then, once the OS has loaded that type's defaults (40..45 M instructions after power-on), turns each knob to its saved position: a short nudge, then the value, so the OS counts it as a turn even when the potentiometer is already there (`MfxRestore`, `docs/MASTER_EFFECT_RESTORE.md`, `mfx_restore_tests`). Checked: MULTI COMP with 200 / 40 / 128 / 0 comes back as 53 14 40 01, as when the knobs are turned. Also: `;` = REWIND and `[` = RETURN TO ZERO; the REC VOLUME pointer is red; pressed black keys are 25 % lighter (`#404040`) and pressed white keys 25 % darker (`#BFBFBF`); the page's LCD Contrast has a Hue slider (round the colour circle at the same lightness, then white) and INV (inverted display).
- [x] **True-peak limiter on the live output** (2026-10-18): Limiter On / Off button right of LCD Contrast on the page, in the window's toolbar, or `--limiter`. A lookahead brickwall limiter after MASTER VOLUME on what `--audio` and the page play: 16x oversampled true-peak detection, -0.1 dBTP inside, 2.2 ms latency on or off, gain linked across the channels. Measured with an independent 32x meter, every test signal comes out at or under -0.08 dBTP (the +,+,-,- worst case: +3.01 in, -0.10 out); signals under the ceiling pass bit for bit. See `docs/LIMITER.md` (`audio_tests` "true-peak limiter").
- [x] **Piano Roll: drawing over recorded controllers, play head** (2026-10-19). Drawing in a controller lane now replaces every value in the snap cells the pointer crosses. Values recorded on the RS7000 sit off the grid; they used to be replaced only at the exact snap tick, so they stood up between the drawn points and could not be clicked. Checked on the owner's AUTOLD track 16: CC 10 had 30 recorded values in bars 2-3, all off the 1/16 grid, and one stroke leaves exactly the 32 drawn ones. New: a `#ADC5FF` play head that follows the sequencer (OS song position `0x8C527B84`, bar in pattern `0x8C527B88`), drawn where the sound being heard is (`docs/PIANO_ROLL.md` "Play head"; `piano_roll_tests`, `ui/tests/piano_roll_test.py`).
- [x] **Piano Roll edits during playback** (2026-10-19). An edit was heard only after the pattern started again, and edits during playback could hang the track's voice. Cause: the sequencer reads each playing track through a stream cursor (OS table `0x8C50CA28`, entry 16 + track: first block, current block, read address; countdown `0x8C524D30 + 2t`), and the piano roll freed the replaced chain while a cursor still read it. Now a track on the old chain is moved to the same time in the new one when it is written, and a replaced chain is freed only once no cursor in use touches it. Checked on AUTOLD track 16: the CC 74 values written while bar 1 plays are heard in bars 3 and 5 of the same pass. pkg42's hang (cursor at block FEFE) no longer happens. Timing stays within a tick, and no blocks leak (`docs/PIANO_ROLL.md` "While it plays"; `piano_roll_tests`).
- [x] **BPM LEDs in bar / beat mode lagged the LCD** (2026-10-19), by 0 to ~120 ms depending on when PLAY was pressed (owner's RS7000: no lag). The OS refreshes those digits only when its sixteenth-note countdown (`0x8C524DB0`, in the clock-pulse handler) runs out. Nothing resets that countdown, so its phase against the bar was arbitrary. The emulator now keeps it in step with the beat countdown (`0x8C524DAC`, reset by PLAY), and the digits change with the bar (2-22 ms, the display routine's interval). `--led-log` added. See `docs/LED_DISPLAY.md` (`led_beat_sync_tests`).
- [x] **Project renamed RS7007** (2026-10-19): the folder and package are `rs7007`; the page, the window title and the panel's
      model badge read RS7007. The badge (MUSIC PRODUCTION STUDIO / Integrated Sampling Sequencer / RS7007) is the owner's
      artwork `ui/src/logo_rs7007.svg`, placed in `ui/src/panel_top.svg` over the old badge's exact position (paths
      `rs7007_*`, one uniform scale fitted to the old letters' box); `src/native_panel_assets.cpp` was regenerated. The
      emulated hardware is still the RS7000 (program names, docs and code keep that name).
- [x] **Piano Roll: a new phrase, and tracks going out of time after CC edits** (2026-10-20).
  * **A new phrase:** a track whose phrase number has no chain yet said "the phrase could not be read". The window
    now takes the header and length from the OS's working copy on its edit page. The first edit creates the phrase,
    and the track is let into play in time: mask `0x8C5256EE`, cursor, and time record.
  * **Out of time after CC edits:** after some CC edits during playback a track stayed out of time until RETURN TO
    ZERO. Moving a playing track to an earlier event of the edited phrase left the sequencer's per-track time record
    (`0x8C5256F4 + 12 × cursor`: time in the bar, bar start, sixteenth) at the old event. Every later delta was
    counted from there: 236 ticks late in a reproduction. The record now moves with the cursor (0 notes off in 400
    rapid edits).
  * **Edits wait for the tick:** edits made during playback are now applied at the start of the sequencer's tick
    (`0x8C0E09D8`, native hook), not between two chunks of instructions in the middle of its work.
  * See `docs/PIANO_ROLL.md` ("Out of time after editing", "A new phrase"); `piano_roll_tests`.
  * Open: the one freeze the owner saw while editing was not reproduced. It may have come from either of these two
    faults.
- [ ] **Serial audio / SSI** (IC57's digital-audio router) (M).
- [x] **MIDI / sample timing profiled; live MIDI OUT scheduled** (2026-10-19). `--timing-log FILE` logs every MIDI OUT message (emulated time of its stop bit), SWP30 key-on, sequencer position, panel key and host delivery. `tools/timing_jitter.py` reports jitter per musical event (each repeat against the median of its repeats), MIDI clock, each section switch (press -> switch, how late the next bar is, missing or doubled notes) and live delivery. `tools/timing_profile.py` runs a section-switching session. On AUTOLD in emulated time, steady state is MIDI note-on RMS 0.16 ms and key-on RMS 0.18 ms (reference: the owner's RS7000, RMS 0.25 / max 2.7 ms). After a switch the OS floods MIDI OUT for ~30 ms (note-offs, controller settings), so notes are up to +2.6..+5.3 ms late and key-ons up to +2.3 ms; the CPU-bound part depends on the CPU-speed guess. Fixes: the SCIFs are synced to the CPU on every access (bytes no longer start up to 250 us off; `--no-scif-sync`). Live MIDI OUT to host ports goes through a scheduler at a steady delay after its emulated time, aligned with the sound (`--midi-latency`, `--midi-immediate`): delivery jitter went from RMS 3.2 ms (max 38) to 0.30-0.43 ms. The page plays MIDI OUT with Web MIDI time stamps. See `docs/TIMING.md` (`midi_scheduler_tests`, panel_test "timed MIDI").

### 4. SmartMedia follow-through
- [x] **The OS mounts the card** (2026-10-16): needed port C bits 1 and 3 high for "card present" (bit 3 had been modelled
      as write protect: "Card/Disk Not Ready"), the chip clock synchronised on port C reads (busy line), the full
      standard CIS (first ten bytes compared with the OS's copy), 0x0000 block-address fields on the CIS block, and
      SCIF TDFE (see above).  SAVE shows the free space, LOAD then OK lists the card's files (`scripts/card_check.sh`).
- [ ] FORMAT and a 64 MB+ card (S-M).  (LOAD of the owner's ALL files and SAVE of ALL to the card work; the saved files are byte-identical, 2026-10-17.)
- [x] Port C polarity: **decided by the owner: do exactly what the firmware does** (bits 1 and 3 = card present, bit 2 = busy,
      as the firmware reads them). The schematic's inverter note is not modelled; it does not matter for the emulation.
- [ ] Optional: automatic export of card changes after inactivity, card
      hot-swap from the host UI, 64 MB+ card testing against the OS (S-M).
- [ ] If the kernel route is slow: call the firmware's NAND routines directly
      (flash `0x1403A4`-`0x141000`) with the card attached, as a stop-gap check (S).

### 5. Integration and quality
- [ ] **Link and run the MAME driver** (`mame/mame_tree/src/mame/yamaha/ymrs7000.cpp`) in a full
      MAME build once ROM dumps can be put in `rs7000.zip`; so far it is only syntax-checked
      against MAME master (M). A/B the LCD against `sed1330_device`.
- [x] **Test the MAME SCIF device**: `mame/scif_test` compiles MAME's real `diserial.cpp` and the device unmodified
      against a stand-in `emu.h` and runs 104 checks (timing, FIFOs, flags, interrupts, errors, loop-back); see its README.
- [ ] **Run the SCIF inside a real MAME build** (S-M): the CPU/INTC/vector wiring (`sh7709s.cpp`, `sh4comn.cpp`,
      `sh3comn.cpp`) and `midi_port_device` are only compile-checked. Needs a MAME build and a test program or the OS.
- [x] A standalone front end: the native panel window (`--panel-native`, README_NATIVE_PANEL.md). Open: a card
      folder chooser. 2026-10-25: drawn from vector artwork at the window's size (lunasvg, MIT, `third_party/lunasvg`),
      sharp at any size. Its toolbar now matches the page's (MIDI CC Pickup, LCD Contrast popup with contrast, hue,
      INV and reset, ABC keys, Limiter, Keys), and the LCD uses the page's colours and its 1/8-pitch dot lines,
      area-averaged at the window's pixel size; 33/33 in its test on Linux and on the Windows build under Wine.
- [ ] CPU accuracy: instruction cycle counts, cache behaviour (if timing or
      cache-flush code turns out to matter), user-break unit (S-M each).
- [ ] Add a build/run CI script and pin the toolchain (S).

## Quick start

See [README_TECHNICAL.md](README_TECHNICAL.md) ("Build" and "Run"). In short:

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j && ctest --test-dir build
./build/rs7000_boot real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin --panel-native --audio pulse
```
